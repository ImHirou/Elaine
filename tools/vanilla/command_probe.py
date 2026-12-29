#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server answer to commands? Record it, on vanilla and on ours, and diff.

    command_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=section,...]
    command_probe.py diff <vanilla.json> <ours.json> [-v]
    command_probe.py vectors <vanilla.json> <attribute_sums.bin>     # what vanilla summed, for the unit test
    tools/vanilla/compare.py command_probe [-k section ...]     # both servers at once, and the diff

`record` joins two bots (tests/integration/mcproto.py, offline mode, creative). A has to be an
operator and B must not be: `console` is a FIFO that is the server's stdin, and once both are
in the probe types `op <nameA>` there (and `deop` at the end). It is also what keeps the server
in step (pace.py): the game stands still but for the ticks a step asks for. Not before A has joined: a vanilla server asked to op a name
it has not seen looks it up at Mojang, and ops the account of that name instead of the bot.
A types commands, right ones and wrong ones; B watches, is given things, teleported, opped,
deopped and in the end kicked. Per step everything either of them is told is logged: system
messages (their text components, byte for byte), block changes, teleports, sounds, entities
that appear, the command tree - and chat: what the two type and what the commands that talk say
(player_chat and disguised_chat, field by field; a message's time is its server's own and is
compared as "now"), with the chat shown, cut down to system messages and hidden, and a third
bot that joins, says a word and leaves - and the time: `/time` on a clock that is stopped for it
(so that it is where each command puts it), every set_time that names a clock, and what the
server suggests for the lines a client asks it about - and health (sections damage and death):
every way of writing `/damage`, what a hit sends to whom, the cooldown of hits, what is
invulnerable, what each difficulty makes of a hit on a player, a mob's death, a player's with
the message everyone reads, the death screen and all that comes back with it, and the falls a
bot takes by its own packets - and how far one packet takes a player (section quick) - and the weather
(section weather): /weather, each step of the rain and of the thunder everyone is told of, tick by
tick, and what one who joins in the rain is told. For those two
sections the world is one a player can be hurt in: the probe puts the difficulty up and the
regeneration of health off, and back afterwards - and hunger (sections difficulty and food):
`/difficulty` and the one game rule, what a sprint, a jump and a hit cost a player (its four
numbers read after each), how one that is full heals, how one with nothing starves on each
difficulty, what a peaceful world gives back - and experience (section experience): every way of
writing `/experience`, what a player is told of its own, an orb as `/data get` shows it tick by
tick - lying still, and drawn to a player - what a player that takes one has then, and what one
that dies leaves and comes back with - and /clear (section clear): what it counts and takes from the
inventory, the crafting grid and the cursor, the slots that change and the grid's result after them -
and the world's spawn (section spawn): /setworldspawn, who is told, where the dead come back and how
they face there - on open ground, in a boat's place, on a slab, on water, on and under a roof (respawn_radius is 0
for it, and each world's spawn is given back after) - and another
dimension (section dimension): `execute in ... run tp`, all a player who goes is told in its order, what the one it
leaves is shown, and the dead who come back in the dimension of their place - and /version, /rotate (a
player told player_rotation), the bars of /bossbar (section bossbar: every way of writing it, what each bot has on its screen for it -
one that joins, dies, or goes to another dimension too), /swing (whose arm, which, how and for how long; a mob's in the first half of a swing
or past it), /ride (section ride: every refusal, two players on one mount, whom the tag
of a /summon has ride), /item (section item: its four ways, a slot of everybody and everything that has any, what is said of one, of
several and of none, what lies there afterwards, modifiers that draw nothing; between two dimensions: section dimension), /spectate, /setidletimeout and /transfer (who is told to leave for where). A player's ticks are its
server's loops, which a step does not count: what belongs together is sent in one write
(`together`), and a step that waits for a player waits for what it expects (`until=`).
`diff` lines two recordings up step by step.

The reference is the vanilla server, run under the rules in AGENTS.md (gamemode=creative, level-type=flat, spawn-protection=0).
tools/vanilla/compare.py starts it and ours and hands `record` the console of each: the probe
keeps a server in step by it (pace.py), so a recording is the same script at the same ticks on
either server, and waits for no clock.

Reading the diff:
  * Use names vanilla has not seen: it saves players, and the first thing A does is teleport
    both bots to a spot of their own (from the names), so that every coordinate a message names
    is the same on both servers and nothing an earlier recording built is in the way.
  * Offline UUIDs come from the names, so the bots' are the same on both servers; the UUID of
    anything summoned is random and replaced by <uuid>.
  * `help` lists every command a server has: only the lines of commands both have are compared.
    The command tree is compared command by command, for the commands ours has: every node of
    ours must be vanilla's (type, parser and its properties, runs or not, suggestions); what
    vanilla has more is listed, not counted (-v prints it).
  * Left out: "made the advancement" messages, grass that turns to dirt under
    a block a command put on it (a random tick, whenever it falls), and the particles and sound
    of a block that /setblock destroy breaks (level_event: block_probe.py records those). An
    entity a command made is listed at the end of its step: vanilla shows it at once, ours with
    the tick's other entities.
  * `list` names the most players a server takes: start ours with vanilla's max-players.
  * Known differences are listed in docs/architecture.md ("Commands", "Health and damage").
"""
from __future__ import annotations

import json
import re
import struct
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from inventory_probe import PICKUP, Actor  # noqa: E402
from pace import VIEW, Lockstep, console_of  # noqa: E402

LOGGED = {"system_chat", "player_chat", "disguised_chat", "set_time", "ticking_state", "ticking_step", "command_suggestions", "block_update", "section_blocks_update", "player_position", "player_look_at", "sound", "stop_sound", "add_entity",
          "remove_entities", "entity_event", "commands", "disconnect", "set_entity_data", "container_set_slot",
          "set_player_inventory", "take_item_entity", "open_screen", "block_entity_data", "open_sign_editor", "level_event",
          "set_held_slot", "game_event", "player_abilities", "player_info_update", "set_camera", "update_attributes",
          "set_health", "damage_event", "hurt_animation", "player_combat_kill", "player_combat_enter", "player_combat_end",
          "respawn", "set_entity_motion", "change_difficulty", "update_mob_effect", "remove_mob_effect", "animate",
          "set_experience", "set_default_spawn_position", "set_cursor_item", "swing_animation", "player_rotation", "transfer",
          "set_chunk_cache_center", "container_set_content", "player_info_remove", "forget_level_chunk", "explode", "add_entity_motion",
          "boss_event"}
# What this server tells whoever merely sees an entity of its attributes (entity::kShown): the ones a
# client reads of what it sees. A vanilla server tells every viewer all of them: of another's
# attributes the rest is left out of both recordings, on purpose.
SHOWN_ATTRIBUTES = {mc.ATTRIBUTE[k] for k in ("kScale", "kNameTagDistance", "kBelowNameDistance", "kMaxHealth", "kBlockInteractionRange")}
ATTRIBUTE_NAMES = {v: k[1:] for k, v in mc.ATTRIBUTE.items() if k not in ("kCount", "kOperations", "kSuppliers") and not k.startswith("kAdd")}
# The sounds a recording keeps beside the one of an item given: what a lock and a sign say.
SIGN_SOUNDS = {mc.SOUND[k]: k for k in ("kBlockChestLocked", "kItemDyeUse", "kItemInkSacUse", "kItemGlowInkSacUse",
                                        "kItemHoneycombWaxOn", "kBlockSignWaxedInteractFail")}
# What the eggs of the section "eggs" make.
EGG_KINDS = {mc.ENTITY_TYPE[k] for k in ("kPolarBear", "kIronGolem", "kCreeper")}
EFFECT_NAMES = {v: k[1:] for k, v in mc.EFFECT.items() if k not in ("kCount", "kColouredParticle", "kAmbientAlpha")}
UUID_RX = re.compile(r"^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$")
ROOT = Path(__file__).resolve().parents[2]


NOTHING_SEEN = b"\x00\x00\x00\x00\x00"   # LastSeenMessages.Update: no offset, no bit, no checksum


class Prober(Actor):
    logged = LOGGED

    def say(self, command: str) -> None:
        self.c.send("chat_command", mc.mc_str(command))

    def say_signed(self, command: str) -> None:
        """As a client sends a line with a message argument: chat_command_signed - without
        signatures, as from a client that has no key (offline mode)."""
        self.c.send("chat_command_signed", mc.mc_str(command) + struct.pack(">qq", int(time.time() * 1000), 0) +
                    mc.varint(0) + NOTHING_SEEN)

    def suggest(self, *lines: str) -> None:
        """command_suggestion: what could come next in this line (as typed, with its slash)?
        Several lines are asked in one write: they are read together."""
        packets = []
        for line in lines:
            self.asked = getattr(self, "asked", 0) + 1
            packets.append(("command_suggestion", mc.varint(self.asked) + mc.mc_str(line)))
        self.c.send_together(*packets)

    def chat(self, message: str) -> None:
        self.c.send("chat", mc.mc_str(message) + struct.pack(">qq", int(time.time() * 1000), 0) + b"\x00" + NOTHING_SEEN)

    def chat_visibility(self, visibility: int) -> None:
        """client_information as the options screen sends it: ChatVisiblity 0 full, 1 system, 2 hidden."""
        self.c.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + mc.varint(visibility) + b"\x01" +
                    b"\x7f" + mc.varint(1) + b"\x00\x01" + mc.varint(0))


SECTIONS = ("basics", "locate", "blocks", "give", "clear", "moving", "entities", "ride", "nbt", "signs", "eggs", "tellraw", "sounds", "talking",
            "time", "tick", "quick", "glide", "gamemode", "attribute", "damage", "death", "sleep", "weather", "spawn", "difficulty", "food", "effect", "experience",
            "dimension", "bed_rule", "bossbar", "item", "permissions")


# ----------------------------------------------------------------------------- the sums of an attribute
#
# An attribute's value is three sums over its modifiers (AttributeInstance.calculateValue), each in
# the order a hash map of fastutil hands its values out - and in floating point the order shows.
# This is a script of modifiers that are added and removed so that the order is put to the test:
# ids that want the same slot of the map's 32, a chain that wraps from the last slot to the first,
# removals that move the keys behind them back, as many of one operation as make the table grow
# to 64 and to 128 slots, and few enough again that it shrinks. The probe plays it on a player's
# luck (which nothing else touches, and whose range the sums stay inside); `vectors` writes what
# vanilla answered out for tests/unit/attributes_test.cpp to replay.

def _java_hash(s: str) -> int:
    h = 0
    for ch in s:
        h = (31 * h + ord(ch)) & 0xFFFFFFFF
    return h


def _slot(identifier: str, slots: int = 32) -> int:
    """Where Object2ObjectOpenHashMap first looks for an Identifier: HashCommon.mix(hashCode()) & mask."""
    namespace, path = identifier.split(":")
    h = ((31 * _java_hash(namespace) + _java_hash(path)) * 0x9E3779B9) & 0xFFFFFFFF
    return (h ^ (h >> 16)) & (slots - 1)


def _ids_at(slot: int, count: int, letter: str) -> list[str]:
    out, i = [], 0
    while len(out) < count:
        if _slot(f"probe:{letter}{i}") == slot:
            out.append(f"probe:{letter}{i}")
        i += 1
    return out


def attribute_sums() -> list[tuple]:
    """("base", "1.5") | ("add", id, amount, operation) | ("remove", id) | ("get",) - amounts as the
    command spells them (Brigadier reads no exponent)."""
    from decimal import Decimal
    amounts = ["0.1", "0.7", "0.000000001", "12.345", "0.0000003", "-0.3", "0.000123", "0.000025", "7.0", "-1.75",
               "0.2", "0.3", "0.00001", "5.5", "0.011"]
    ops: list[tuple] = [("base", "1.5")]
    used = [0]
    get = ("get",)

    def add(name: str, operation: str = "add_value", scale: str = "1") -> None:
        amount = Decimal(amounts[used[0] % len(amounts)]) * Decimal(scale)
        used[0] += 1
        ops.append(("add", name, format(amount.normalize(), "f"), operation))

    # Three that want slot 10, with one of slot 11 and one of 12 between them; the first goes, and comes back.
    a, b, c = _ids_at(10, 3, "a"), _ids_at(11, 1, "b")[0], _ids_at(12, 1, "c")[0]
    for name in (a[0], b, a[1], c, a[2]):
        add(name)
    ops.append(get)
    ops += [("remove", a[0]), get]
    add(a[0])
    ops.append(get)
    # Three that want the last slot and one that wants the first: the chain wraps.
    w, x = _ids_at(31, 3, "w"), _ids_at(0, 1, "x")[0]
    for name in (w[0], w[1], x, w[2]):
        add(name)
    ops.append(get)
    ops += [("remove", w[0]), get]
    # The other two operations, each with keys that collide.
    m, t = _ids_at(5, 3, "m") + _ids_at(6, 1, "n"), _ids_at(20, 3, "t") + _ids_at(21, 1, "u")
    for name in m:
        add(name, "add_multiplied_base", "0.01")
    ops.append(get)
    for name in t:
        add(name, "add_multiplied_total", "0.004")
    ops.append(get)
    ops += [("remove", m[0]), ("remove", t[1]), get]
    # add_value holds 8 by now. The 25th makes its table 64 slots, the 49th 128.
    grown = [f"probe:g{i}" for i in range(48)]
    for i, name in enumerate(grown):
        add(name)
        if i in (15, 16, 39, 40, 47):
            ops.append(get)
    # ...and back: under 24 it is 64 slots again, under 12 it is 32 - filled from the old table's
    # last slot down, which is no order anything was put in.
    for i in range(48):
        ops.append(("remove", grown[7 * i % 48]))
        if i in (31, 32, 33, 43, 44, 45, 47):
            ops.append(get)
    add(_ids_at(10, 4, "a")[3])
    ops.append(get)
    return ops


def vectors(recording: str, out_path: str) -> None:
    """What a vanilla server answered to the script above, as tests/unit/data/attribute_sums.bin:
    per step a byte - 0 the base (a double follows), 1 a modifier added (a byte of length, its id,
    a double, a byte for the operation), 2 one removed (length, id), 3 the value asked (a double:
    what vanilla said) - doubles as their bits, big-endian."""
    rec = json.load(open(recording))
    told = [st for st in rec["steps"] if st.get("section") == "attribute" and st["step"].startswith("/attribute @s minecraft:luck ")]
    script = attribute_sums()
    if len(told) < len(script):
        sys.exit(f"{recording}: {len(told)} steps about luck, the script has {len(script)}")
    operations = {"add_value": 0, "add_multiplied_base": 1, "add_multiplied_total": 2}
    success = {"base": "commands.attribute.base_value.set.success", "add": "commands.attribute.modifier.add.success",
               "remove": "commands.attribute.modifier.remove.success", "get": "commands.attribute.value.get.success"}
    out = bytearray()
    for op, st in zip(script, told):
        said = [mc.Reader(bytes.fromhex(data)).nbt() for kind, data in st["A"] if kind == "system_chat"]
        if len(said) != 1 or not isinstance(said[0], dict) or said[0].get("translate") != success[op[0]]:
            sys.exit(f"{st['step']}: answered {said}")
        if op[0] == "base":
            out += b"\0" + struct.pack(">d", float(op[1]))
        elif op[0] == "add":
            out += b"\1" + bytes([len(op[1])]) + op[1].encode() + struct.pack(">d", float(op[2])) + bytes([operations[op[3]]])
        elif op[0] == "remove":
            out += b"\2" + bytes([len(op[1])]) + op[1].encode()
        else:
            value = said[0]["with"][2]
            if not isinstance(value, float):
                sys.exit(f"{st['step']}: the value came as {value!r}")
            out += b"\3" + struct.pack(">d", value)
    Path(out_path).write_bytes(bytes(out))
    print(f"wrote {out_path}: {len(script)} steps, {sum(op[0] == 'get' for op in script)} values")


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set | None = None) -> None:
    """`only`: the sections to play (SECTIONS; a part of a name will do). The beginning - joining,
    the operator, the spot - is always played; a recording of some sections is compared with
    another of the same ones.

    The game stands still but for the ticks of a step (pace.py): a line is read and answered by
    a frozen game, then so many ticks pass, on either server the same."""
    steps: list[dict] = []
    current = ["setup"]

    def section(name: str) -> None:
        assert name in SECTIONS
        current[0] = name

    def wanted() -> bool:
        return not only or current[0] == "setup" or any(word in current[0] for word in only)

    name_c = (name_a + "C")[:16]     # a third, who only comes by
    type_line = console_of(console)
    lock = Lockstep(type_line)
    a, b = Prober(port, name_a), Prober(port, name_b)
    for bot in (a, b):
        bot.begin(lock)

    def type_on_console(line: str) -> None:
        type_line(line)
        lock.step(2)

    def step(name: str, action=None, ticks: int = 5, loops: int = 0, until=None):
        """Does `action` and takes what the bots are sent for it: what a frozen game answers,
        and what `ticks` ticks of it bring. `loops`: so many loops of the server more, whatever
        the game does in them; `until()`: ...and loops until that holds (the part about /tick,
        where the game is A's to freeze and to run, and a step lets no ticks pass by itself)."""
        if not wanted():
            return
        mark_a, mark_b = len(a.log), len(b.log)
        if action:
            action()
        lock.step(ticks)
        for _ in range(loops):
            lock.mark()
        end = time.time() + 30
        while until and not until(a.log[mark_a:]):
            if time.time() > end:
                raise SystemExit(f"{name}: what it waits for did not come")
            lock.mark()
        steps.append({"step": name, "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    # (Nothing spawns by itself while this records: a horse that walks by is a row of its own.
    # The rule is put back at the end.)
    type_on_console("gamerule minecraft:spawn_mobs false")
    type_on_console(f"op {name_a}")   # A is told its level and sent the commands that come with it

    def run(command: str, bot=a, ticks: int = 5):
        step(("" if bot is a else "B: ") + "/" + command, lambda: bot.say(command), ticks)

    # The tree as each was sent it: B on joining, A then and again as an operator.
    steps.append({"step": "joined", "A": [x for x in a.log if x[0] in ("commands", "entity_event")],
                  "B": [x for x in b.log if x[0] in ("commands", "entity_event")]})

    # A spot of its own for every pair of names, far from where anything else happened.
    spot = zlib.crc32((name_a + name_b).encode())
    ox, oz = 4000 + spot % 500 * 32, 4000 + spot // 500 % 500 * 32
    oy = -60    # on top of a flat world's grass
    # (The chunks out there are made when somebody comes: waited for, before anything is done in them.)
    step("A goes to its spot", lambda: a.say(f"tp {ox} {oy} {oz}"))
    lock.chunks(a)
    step("...and fetches B", lambda: a.say(f"tp {name_b} {ox + 2} {oy} {oz}"))
    lock.chunks(b)
    origin = (ox, oy, oz)

    section("basics")
    run("list")
    run("list uuids")
    run("list", b)
    run("seed")
    run("seed", b)            # not an operator's: unknown to it
    run("version")            # (its build time a Date of the jar's, written where both servers are)
    run("version", b)
    run("help")
    run("help setblock")
    run("help tp")
    run("help teleport @s")
    run("help nonsense")

    # ---- /locate: how a structure is named, and what is said of one that is not found. The world of this probe
    # has no structures (flat, generate-structures=false): every search is over at once. Where structures are,
    # and which is the nearest, is structure_probe.py's (`locate`).
    section("locate")
    run("locate structure village_plains")
    run("locate structure minecraft:buried_treasure")
    run("locate structure #village")
    run("locate structure #minecraft:on_treasure_maps")
    run("locate structure fortress")                  # of another dimension
    run("locate structure nonsense")                  # no such structure
    run("locate structure #nonsense")                 # no such tag
    run("locate structure elsewhere:village_plains")
    run("locate structure #")
    run("locate structure Village")                   # no identifier
    run("locate structure #Village")
    run("locate structure a:b:c")
    run("locate structure #a:b:c")
    run("locate structure village_plains here")
    run("locate structure")
    run("locate")
    run("locate structure village_plains", b)         # not an operator's
    for line in ("/locate ", "/locate structure ", "/locate structure #", "/locate structure vil", "/locate structure #vil",
                 "/locate structure #minecraft:on_", "/locate structure minecraft:ruin", "/locate structure RUIN", "/locate structure o"):
        step(f"suggestions: {line!r}", lambda line=line: a.suggest(line))

    # ---- blocks
    section("blocks")
    run("setblock ~ ~ ~2 stone")
    run("setblock ~ ~ ~2 stone")                      # nothing changes: failed
    run("setblock ~ ~ ~2 minecraft:glowstone keep")   # not air: failed
    run("setblock ~ ~ ~2 glowstone replace")
    run("setblock ~ ~ ~2 air destroy")                # drops the glowstone dust
    run("setblock ~ ~1 ~2 chest[facing=east]")
    run("setblock ~1 ~1 ~2 chest[facing=east,type=left] strict")
    run("setblock ~ ~1 ~2 air")
    run("setblock ~1 ~1 ~2 air")
    run("setblock ~ 5000 ~ stone")                    # out of the world
    run("setblock ~ ~ ~2 nonsense")
    run("setblock ~ ~ ~2 chest[facing=up]")
    run("setblock ~ ~ ~2 chest[colour=red]")
    run("setblock ~ ~ ~2 #logs")
    run("setblock ~ ~")
    run("setblock ~ ~ ~2")
    run("setblock ~ ~ ~2 stone please")
    run("fill ~-2 ~ ~3 ~2 ~2 ~5 stone")
    run("fill ~-2 ~ ~3 ~2 ~2 ~5 glowstone hollow")
    run("fill ~-2 ~ ~3 ~2 ~2 ~5 oak_planks outline")
    run("fill ~-2 ~ ~3 ~2 ~2 ~5 stone replace oak_planks")
    run("fill ~-2 ~ ~3 ~2 ~2 ~5 dirt replace #minecraft:planks")   # none left: failed
    run("fill ~-2 ~ ~3 ~2 ~2 ~6 cobblestone keep")
    run("fill ~-2 ~ ~3 ~2 ~2 ~6 air")
    run("fill ~-2 ~ ~3 ~2 ~2 ~6 air")                 # nothing changes: failed
    run("fill ~ ~ ~ ~100 ~100 ~100 stone")            # too many
    run("fill ~ ~ ~3 ~ ~ ~3 tnt strict")
    run("fill ~ ~ ~3 ~ ~ ~3 air destroy")             # the TNT comes out as an item

    # ---- items
    section("give")
    run("give @s diamond")
    run("give @s minecraft:stone 3")
    run(f"give {name_b} oak_planks 64")
    run("give @a stick 2")
    run("give @s ender_pearl 1601")                   # more than a hundred stacks of 16
    run("give @s stone 0")
    run("give @s nonsense")
    run("give Nobody stone")
    run("give @e stone")
    # ...with components: `item[type=value,!type]`, each value a tag read by the component's Codec
    run("give @s diamond_sword[damage=3]")
    run("give @s stone[custom_name=\"Named\",lore=[\"a\",{text:\"b\",color:\"red\"}]]")
    run("give @s diamond_sword[enchantments={sharpness:5},unbreakable={}] 1")
    run("give @s stone[rarity=epic,!lore]")
    run("give @s stone[item_name={translate:\"block.minecraft.dirt\"}]")
    run("give @s stone[max_stack_size=16] 20")
    run("give @s stone[ damage = 3 , !lore ]")
    run("give @s stone[!damage]")
    run("give @s stone[]")
    run("give @s written_book[written_book_content={title:\"T\",author:\"A\",pages:[\"one\",{text:\"two\",bold:true}]}]")
    run("give @s potion[potion_contents=\"swiftness\"]")
    run("give @s firework_rocket[fireworks={flight_duration:2b,explosions:[{shape:\"star\",colors:[I;255,65280]}]}]")
    run("give @s stone[custom_data={b:1,a:\"x\"}]")
    run("give @s potion[potion_contents={custom_effects:[{id:\"slowness\",amplifier:1b,duration:10,hidden_effect:{duration:500}}]}]")
    run("give @s stone[max_stack_size=64,rarity=common,!damage]")   # all as the item is: no components
    run("give @s shield[base_color=red]")
    # stacks in stacks, and the other components that are only data
    run("give @s shulker_box[container=[{slot:2,item:{id:\"stone\",count:5}},{slot:0,item:\"dirt\"}]]")
    run("give @s shulker_box[container=[{slot:0,item:{id:\"diamond_sword\",count:2}}]]")          # more than a stack of swords
    run("give @s shulker_box[container=[{slot:0,item:{id:\"stone\",count:65}}]]")
    run("give @s shulker_box[container=[{slot:0,item:{id:\"stone\",count:100}}]]")
    run("give @s shulker_box[container=[{slot:256,item:\"stone\"}]]")
    run("give @s bundle[bundle_contents=[\"stone\",{id:\"diamond_sword\",components:{damage:3,\"!lore\":{}}}]]")
    run("give @s bundle[bundle_contents=[{id:\"stone\",components:{creative_slot_lock:{}}}]]")   # no such component, in a tag
    run("give @s crossbow[charged_projectiles=[{id:\"arrow\"}]]")
    run("give @s decorated_pot[pot_decorations={front:\"brick\",back:{id:\"angler_pottery_sherd\"}}]")
    run("give @s bee_nest[bees=[{entity_data:{id:\"bee\",NoAI:1b},ticks_in_hive:5,min_ticks_in_hive:2400}]]")
    run("give @s stone[custom_model_data={floats:[1.5f,2],flags:[1b,0b],strings:[\"a\"],colors:[255]}]")
    run("give @s iron_chestplate[trim={material:\"gold\",pattern:\"coast\"}]")
    run("give @s compass[lodestone_tracker={target:{dimension:\"the_nether\",pos:[I;-5,70,1000]},tracked:0b}]")
    run("give @s stone[break_sound=\"item.shield.break\"]")
    run("give @s stone[break_sound={sound_id:\"probe:crack\",range:16}]")
    run("give @s stone[break_sound=\"no.such.sound\"]")
    run("give @s knowledge_book[recipes=[\"stick\",\"probe:nothing\"]]")
    run("give @s chest[container_loot={loot_table:\"chests/simple_dungeon\",seed:5}]")
    run("give @s filled_map[map_decorations={here:{type:\"red_x\",x:1,z:2.5d,rotation:90}}]")
    run("give @s debug_stick[debug_stick_state={oak_stairs:\"facing\"}]")
    run("give @s arrow[intangible_projectile={}]")
    run("give @s stone[wolf/variant=snowy,rabbit/variant=evil,horse/variant=dark_brown,villager/variant=taiga]")
    run("give @s stone[fox/variant=1]")
    run("give @s stone[provides_banner_patterns=\"#pattern_item/globe\"]")
    run("give @s stone[provides_banner_patterns=[globe,creeper]]")
    run("give @s stone[provides_banner_patterns=\"#no_such_tag\"]")
    run("give @s stone[creative_slot_lock={}]")
    run("give @s player_head[profile={id:[I;1,2,3,4],name:\"ProbeHead\",properties:[{name:\"textures\",value:\"abc\"}]}]")
    run("give @s player_head[profile={properties:{textures:[\"a\",\"b\"]},model:\"slim\"}]")
    run("give @s player_head[profile={name:\"has space\"}]")
    run("give @s compass[lodestone_tracker={}]")
    run("give @s chest[lock={items:\"#logs\",count:{min:1,max:1},components:{damage:3}}]")
    run("give @s chest[lock={count:{min:5,max:1}}]")
    run("give @s potion")
    run("give @s diamond_sword[max_stack_size=16]")   # what wears down cannot be stacked
    run("give @s stone[damage=3,damage=4]")
    run("give @s stone[nonsense=1]")
    run("give @s stone[creative_slot_lock={}]")       # a component that only travels
    run("give @s stone[damage=]")
    run("give @s stone[damage=-1]")
    run("give @s stone[rarity=legendary]")
    run("give @s stone[damage 3]")
    run("give @s stone[damage=3")
    run("give @s stone[damage=3,]")
    run("give @s stone[")
    run("give @s stone[!")
    run("give @s stone[damage=3]x")

    # ---- /clear: what a predicate takes, in the inventory's slots in their order, the 2x2 grid and the cursor;
    # counted, or taken so many at the most; the slots that changed and then the grid's result (inventoryMenu.
    # slotsChanged), every time. B's things are put in place unrecorded: by the console, and as its own client would -
    # a helmet worn, a stone in the off hand, three in the grid (a button is what they make), five on the cursor.
    section("clear")
    if wanted():
        type_on_console("clear @a")
        type_on_console(f"give {name_b} stone 10")   # the inventory's first slot
        type_on_console(f"give {name_b} dirt 5")     # ...and its second
        b.give(5, "kIronHelmet", 1)
        b.give(45, "kStone", 2)
        b.give(1, "kStone", 3)
        b.give(20, "kStone", 5)
        lock.step(2)
        b.click(20, 0, PICKUP, changed={20: None}, carried=(mc.ITEM["kStone"], 5))
        lock.step(2)
    run(f"clear {name_b} stone 0")                    # counted: twenty, and nothing changes
    run(f"clear {name_b} stone 12")                   # the first slot's ten, then the off hand's two
    run(f"clear {name_b} #dirt 2")
    run(f"clear {name_b}")                            # the rest: the grid's cell tells its result at once
    run(f"clear {name_b}")                            # nothing: an error, and the result once more
    run("clear @a")
    run("clear @a stone 0")
    run("clear")                                      # A's own
    run("clear", b)                                   # not an operator's
    if wanted():
        type_on_console("give @a dirt 3")
    run("clear @a dirt 0")
    run("clear @a dirt 4")                            # so many of each player's
    if wanted():
        type_on_console(f"give {name_a} stone")
    run("clear @a *")                                 # only A had any: named
    run(f"clear {name_b}  stone 1")                   # (each term of a predicate's grammar skips whitespace)
    run(f"clear {name_b} nonsense")
    run(f"clear {name_b} #nonsense")
    run(f"clear {name_b} Stone")
    run(f"clear {name_b} #")
    run(f"clear {name_b} stone -1")
    run(f"clear {name_b} stone x")
    run(f"clear {name_b} stone 1 more")
    run("clear Nobody")
    run("clear @e")

    # ---- moving
    section("moving")
    run("tp ~ ~5 ~")
    run(f"tp @s {ox}.5 {oy} {oz}.5 90 45")
    run("tp @s ~ ~ ~ ~10 ~")
    # Facing: a place, an entity's feet, its eyes - and what the angles come to (Mth.atan2).
    run(f"tp @s ~ ~ ~ facing {ox + 3} {oy + 2} {oz - 4}")
    run("data get entity @s Rotation")
    run("tp @s ~ ~ ~ facing ~-1.3 ~-7 ~0.2")
    run("data get entity @s Rotation")
    run(f"tp @s ~ ~ ~ facing entity {name_b}")
    run("data get entity @s Rotation")
    run(f"tp @s ~ ~ ~ facing entity {name_b} eyes")
    run("data get entity @s Rotation")
    run(f"tp @s ~ ~ ~ facing entity {name_b} feet")
    run(f"tp @a ~ ~ ~ facing entity {name_a} eyes")   # each to A's eyes, A itself too
    run(f"tp {name_b} {ox + 2} {oy} {oz} facing entity @s")
    run("tp @s ~ ~ ~ facing entity Nobody")
    run("tp @s ~ ~ ~ facing entity @a")
    run(f"tp @s ~ ~ ~ facing entity {name_b} nose")
    run("tp @s ~ ~ ~ facing")
    run("tp @s ~ ~ ~ facing entity")
    run("tp @s ~ ~ ~ facing ~ ~")
    run(f"tp @s 0 30000000 0 facing entity {name_b}")
    run(f"tp @s {ox}.5 {oy} {oz}.5 90 45")
    run(f"tp {name_b}")
    run(f"teleport {name_b} {name_a}")
    run(f"tp @a {ox} {oy + 1} {oz}")
    run(f"tp {name_b} {ox + 2} {oy} {oz}")
    run(f"tp {ox} {oy} {oz}")
    run("tp @s 0 30000000 0")                         # outside the world
    run("tp ~ ~")
    run("tp Nobody")
    run("tp @e[type=nonsense]")
    run("tp @e[type=player,limit=0]")
    run("tp @x")
    run(f"tp @a[name={name_b},distance=..10] ~ ~ ~")
    # /rotate: a player is told player_rotation - what its client adds to where it looks, where "~" was written.
    run("rotate @s 90 45")
    run("rotate @s ~10 ~-100")
    run(f"rotate {name_b} -30 10")
    run(f"rotate {name_b} ~ ~")
    run(f"rotate @s facing entity {name_b} eyes")
    run(f"rotate @s facing {ox + 3} {oy + 2} {oz - 4}")
    run("rotate Nobody 0 0")
    run("rotate @e 0 0")
    run("rotate @s 1")
    run("rotate @s facing")
    run(f"tp @s {ox} {oy} {oz} 0 0")

    # ---- entities
    section("entities")
    run("summon armor_stand ~ ~ ~3")
    run("summon minecraft:armor_stand ~1 ~ ~3")
    run("kill @e[type=armor_stand,distance=..10,limit=1,sort=nearest]")
    run("summon armor_stand ~2 ~ ~3")
    run("kill @e[type=armor_stand,distance=..10]")
    run("kill @e[type=armor_stand,distance=..10]")    # none left
    run("summon item ~ ~ ~3")
    run("summon player")
    run("summon nonsense")
    run("summon armor_stand 0 30000000 0")
    run("summon creeper ~ ~ ~3")                       # (the game is peaceful: SummonCommand's ERROR_FAILED_PEACEFUL)
    # /rotate of a mob: what it is turned to, as its tag says it (an angle "~" is against A's own).
    run('summon pig ~ ~ ~3 {NoAI:1b,Tags:["probe"]}')
    run("rotate @e[tag=probe,limit=1] 30 -20")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    run("rotate @e[tag=probe,limit=1] ~5 ~-200")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    run("rotate @e[tag=probe,limit=1] facing entity @s eyes")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    run("rotate @e[tag=probe,limit=1] facing ~-1.3 ~-7 ~0.2")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    # /swing: A's own arm, both players', the pig's - a stab of twenty ticks; one tick on, and ten on, it is in
    # the first half of that (no swing, counted all the same); eleven on it is past it.
    run("swing")
    run("swing @a offhand")
    run("swing @e[tag=probe] offhand stab 20", ticks=1)
    run("swing @e[tag=probe]", ticks=9)
    run("swing @e[tag=probe] mainhand whack", ticks=1)
    run("swing @e[tag=probe] mainhand none 2147483647")
    run("swing @e[type=armor_stand]")
    run("swing @e[tag=probe] mainhand sideways")
    run("swing @e[tag=probe] mainhand stab 0")
    run("kill @e[tag=probe]")
    run('summon item ~ ~ ~3 {Tags:["probe"],Item:{id:"stone",count:1},PickupDelay:32767}')
    run("swing @e[tag=probe]")                       # nothing that lives
    run("kill @e[tag=probe]")

    # ---- NBT: what `/data get` shows of a block entity, an entity, a storage; paths; tags as
    # text (SNBT) where a command takes one - right ones, and wrong ones for the error and its place
    # An entity out of a tag: a name, whether it is heard and thinks, tags to find it by; an armor
    # stand's pose and what it wears; an item that is something; a fuse. (Each is found by a tag
    # of its own and killed again.)
    run('summon pig ~ ~ ~3 {CustomName:"Bob",CustomNameVisible:1b,NoAI:1b,Silent:1b,Glowing:1b,Tags:["probe","y","probe"],'
        'Rotation:[90f,0f],data:{from:"a probe"},foo:1b}')
    run("data get entity @e[tag=probe,limit=1] CustomName")
    run("data get entity @e[tag=probe,limit=1] Tags")
    run("data get entity @e[tag=y,limit=1] data")
    run("data get entity @e[name=Bob,limit=1] NoAI")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    run("tp @e[tag=probe,limit=1] ~ ~ ~3 facing entity @s eyes")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    run("tp @e[tag=probe,limit=1] ~ ~ ~3 facing ~4 ~7 ~-2")
    run("data get entity @e[tag=probe,limit=1] Rotation")
    run("data get entity @e[tag=nope,limit=1]")
    run("kill @e[tag=probe]")
    # A UUID that a tag gives (one that no vanilla server has seen): the entity has it, a command finds it by it, and no
    # second one of it is added - nor one of a player's; three ints are no UUID.
    ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("a pig of " + name_a)))
    given, his = "[I;%d,%d,%d,%d]" % ints, "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b)))
    found = "%s-%s-%s-%s-%s" % re.fullmatch("(.{8})(.{4})(.{4})(.{4})(.{12})", mc.offline_uuid("a pig of " + name_a)).groups()
    run(f'summon pig ~ ~ ~3 {{Tags:["probe"],NoAI:1b,UUID:{given}}}')
    run(f"data get entity {found} Tags")
    run(f"summon cow ~ ~ ~5 {{NoAI:1b,UUID:{given}}}")
    run(f"summon cow ~ ~ ~5 {{NoAI:1b,UUID:{his}}}")
    run('summon cow ~ ~ ~5 {Tags:["probe"],NoAI:1b,UUID:[I;1,2,3]}')
    run("kill @e[tag=probe]")
    # Whom an entity has in mind is who has the UUID, here or not (EntityReference): who hurt it, whom an item is for.
    run('summon pig ~ ~ ~3 {Tags:["probe"],NoAI:1b,last_hurt_by_player:[I;1,2,3,4],last_hurt_by_player_memory_time:1000000,'
        "last_hurt_by_mob:[I;5,6,7,8],ticks_since_last_hurt_by_mob:3}")
    run("data get entity @e[tag=probe,limit=1] last_hurt_by_player")
    run("data get entity @e[tag=probe,limit=1] last_hurt_by_mob")
    run("kill @e[tag=probe]")
    for owner in ("[I;1,2,3,4]", "[1,2,3,4,5]", "[I;1,2,3]"):       # (a list is as good, and of more than four the first)
        run('summon item ~ ~ ~3 {Tags:["probe"],Item:{id:"stone",count:1},PickupDelay:32767,Owner:%s}' % owner)
        run("data get entity @e[tag=probe,limit=1] Owner")
        run("kill @e[tag=probe]")
    run('summon armor_stand ~ ~ ~3 {Tags:["probe"],ShowArms:1b,NoBasePlate:1b,Invisible:1b,Pose:{Head:[10f,20f,30f],Body:[0f,0f,0f]},'
        'equipment:{head:{id:"diamond_helmet",components:{damage:5}},mainhand:{id:"stone",count:3}}}')
    run("data get entity @e[tag=probe,limit=1] Pose")
    run("data get entity @e[tag=probe,limit=1] equipment")
    run("data get entity @e[tag=probe,limit=1] ShowArms")
    run("kill @e[tag=probe]")
    run('summon item ~ ~ ~3 {Tags:["probe"],Item:{id:"diamond",count:3,components:{rarity:"epic"}},PickupDelay:32767}')
    run("data get entity @e[tag=probe,limit=1] Item")
    run("kill @e[tag=probe]")
    run('summon tnt ~ ~ ~3 {Tags:["probe"],fuse:2000s}')
    run("kill @e[tag=probe]")
    run('summon pig ~ ~ ~3 {Tags:["probe"],Health:3f,PersistenceRequired:1b,Motion:[0d,50d,0d]}')    # a motion that is none
    run("data get entity @e[tag=probe,limit=1] Health")
    run("data get entity @e[tag=probe,limit=1] PersistenceRequired")
    run("kill @e[tag=probe]")
    # Numbers of another kind, or larger, than the field they are for: what a getter reads (a fraction goes down, a boolean is
    # the low byte), and what a codec does (a fraction goes toward zero, a boolean is any number but nought).
    horns = ("HasLeftHorn", "HasRightHorn", "IsScreamingGoat")
    for mob, tag, paths in (
            ("goat", "HasLeftHorn:-0.5d,HasRightHorn:0.5d,IsScreamingGoat:256", horns),
            ("goat", "HasLeftHorn:-0.5f,HasRightHorn:0.9f,IsScreamingGoat:4294967296L", horns),
            ("goat", "HasLeftHorn:-1e300d,HasRightHorn:1e300d,IsScreamingGoat:4294967297L", horns),
            ("cow", "ForcedAge:-2.5d,AgeLocked:-0.5f", ("ForcedAge", "AgeLocked")),
            ("cow", "ForcedAge:2147483648.5d,AgeLocked:300", ("ForcedAge", "AgeLocked")),
            ("sheep", "Color:257,Sheared:256", ("Color", "Sheared")),
            ("sheep", "Color:1.9d,Sheared:-0.5d", ("Color", "Sheared")),
            ("pig", 'active_effects:[{id:"minecraft:speed",duration:-1,ambient:256,show_icon:0.5d}]',
             ("active_effects[0].ambient", "active_effects[0].show_icon")),
            ("armadillo", 'Brain:{memories:{"minecraft:danger_detected_recently":{value:0.5d},"minecraft:gaze_cooldown_ticks":{value:-2.9d}}}',
             ('Brain.memories."minecraft:danger_detected_recently".value', 'Brain.memories."minecraft:gaze_cooldown_ticks".value')),
            ("item", 'PickupDelay:32767,Item:{id:"firework_star",components:{firework_explosion:{shape:"star",has_trail:256,has_twinkle:0.5d}}}',
             ("Item.components",)),
            # ...what counts, from an int's or a short's ends: Java's sums wrap (five ticks lie between one line and the next);
            ("item", 'PickupDelay:40000,Age:-32768,Health:300,Item:{id:"stone",count:1}', ("PickupDelay", "Age", "Health")),
            ("item", 'PickupDelay:32767,Age:-20,Item:{id:"stone",count:1}', ("PickupDelay", "Age")),
            ("experience_orb", "Count:2147483647,Age:-20000,Value:40000", ("Count", "Age", "Value")),
            ("cow", "Age:-2147483648,ForcedAge:-2147483648", ("Age", "ForcedAge")),
            ("cow", "TicksFrozen:-2147483648", ("TicksFrozen",)),
            ("cow", "TicksFrozen:-5", ("TicksFrozen",)),
            ("cow", "TicksFrozen:300", ("TicksFrozen",)),
            ("cow", "InLove:-5", ("InLove",)),
            ("cow", "InLove:600,Age:6000", ("InLove",)),
            ("cow", "InLove:600,Age:1", ("InLove", "Age")),
            ("camel_husk", "InLove:-5", ("InLove",)),
            ("chicken", "EggLayTime:-2147483648", ("EggLayTime",)),
            # (A block is named by its `id`: the first two of these name none, and are sand.)
            ("falling_block", 'BlockState:{Name:"sand"},NoGravity:1b,Time:2147483647', ("Time",)),
            ("falling_block", 'BlockState:{Name:"gravel"},NoGravity:1b,Time:5,DropItem:0b,CancelDrop:1b',
             ("BlockState", "DropItem", "CancelDrop")),
            ("falling_block", 'BlockState:{id:"gravel"},NoGravity:1b,Time:2147483647', ("BlockState", "Time")),
            ("pig", 'active_effects:[{id:"minecraft:speed",amplifier:2,duration:1000,hidden_effect:{amplifier:1,duration:2000,'
             'hidden_effect:{duration:-2147483648}}}]', ("active_effects",)),
            # ...and so many ints, of a list or of more than so many.
            ("arrow", "NoGravity:1b,Owner:[1,2,3,4,5]", ("Owner",)),
            ("arrow", "NoGravity:1b,Owner:[1,2,3]", ("Owner",)),
            ("vindicator", "patrol_target:[7,-60.9d,9L]", ("patrol_target",))):
        run(f'summon {mob} ~ ~ ~3 {{Tags:["probe"],{"" if mob == "item" else "NoAI:1b,"}{tag}}}')
        for path in paths:
            run(f"data get entity @e[tag=probe,limit=1] {path}")
        run("kill @e[tag=probe]")
    for tag in ("-0.5d", "256", "0.9f"):
        run(f"setblock ~ ~ ~3 oak_sign{{is_waxed:{tag}}}")
        run("data get block ~ ~ ~3 is_waxed")
        run("setblock ~ ~ ~3 air")
    # The same of a block's: counters, times worked out of a speed that is next to nothing, a clamp whose upper end is the lesser.
    # (None of a spawner whose delays lie further apart than an int: a vanilla server stops at its nextInt.)
    lit, stones = "lit_time_remaining:1000,lit_total_time:1000", 'Items:[{Slot:0b,id:"cobblestone",count:2}]'
    beef = 'Items:[{Slot:0b,id:"beef",count:1}]'
    for block, paths in (
            ("hopper{TransferCooldown:-2147483648}", ("TransferCooldown",)),
            ("crafter{crafting_ticks_remaining:-2147483648}", ("crafting_ticks_remaining",)),
            ("crafter{crafting_ticks_remaining:-5}", ("crafting_ticks_remaining",)),
            ("crafter{crafting_ticks_remaining:300}", ("crafting_ticks_remaining",)),
            (f"furnace{{{lit},cooking_time_spent:2147483647,cooking_total_time:200,{stones}}}", ("cooking_time_spent",)),
            (f"furnace{{{lit},speed_multiplier:1e-30f,cooking_time_spent:199,cooking_total_time:200,{stones}}}",
             ("cooking_time_spent", "cooking_total_time", "Items")),
            ("furnace{cooking_time_spent:10,cooking_total_time:-5}", ("cooking_time_spent",)),
            ('brewing_stand{Fuel:1,speed_multiplier:1e-30f,Items:[{Slot:0b,id:"potion",components:{potion_contents:{potion:"water"}}},'
             '{Slot:3b,id:"nether_wart",count:1}]}', ("BrewTime", "total_brew_time")),
            (f"campfire{{{beef},CookingTimes:[I;2147483647,0,0,0],CookingTotalTimes:[I;600,0,0,0]}}", ("CookingTimes",)),
            (f"campfire[lit=false]{{{beef},CookingTimes:[I;10,0,0,0],CookingTotalTimes:[I;-5,0,0,0]}}", ("CookingTimes",)),
            ("beehive{flower_pos:[1,2,3,4]}", ("flower_pos",)),
            ("beehive{flower_pos:[1,2]}", ("flower_pos",))):
        run(f"setblock ~ ~ ~3 {block}")
        for path in paths:
            run(f"data get block ~ ~ ~3 {path}")
        run("setblock ~ ~ ~3 air")
    # What a comparator holds is a signal above nought alone; and it takes in a command block's successes as many as they are.
    for signal in (-5, 5, 20, -2147483648):
        run("setblock ~ ~ ~3 redstone_lamp")
        run(f"setblock ~-1 ~ ~3 comparator[facing=west,powered=true]{{OutputSignal:{signal}}}", ticks=10)
        run("setblock ~-1 ~ ~3 air")
        run("setblock ~ ~ ~3 air")
    run("setblock ~ ~ ~3 comparator[facing=west]")
    for successes in (20, -3, 2147483647):
        run(f"setblock ~-1 ~ ~3 command_block{{SuccessCount:{successes}}}")
        run("data get block ~ ~ ~3 OutputSignal")
    run("setblock ~-1 ~ ~3 air")
    run("setblock ~ ~ ~3 air")
    run("summon pig ~ ~ ~3 {")
    run("summon pig ~ ~ ~3 {a:}")

    # ---- /ride (RideCommand): who gets on whom, in which words, and what is refused; and whom a tag has ride (/summon). Where
    # everybody is then is ride_probe.py's.
    section("ride")
    run("ride")
    run("ride @s")
    run("ride @s mount")
    run("ride @s sit")
    run("ride Nobody dismount")
    run("ride @a dismount")                                  # one, and not all of them
    run("ride @s mount @a")
    run("ride @s mount Nobody")
    run("ride @s mount @e[tag=nobody,limit=1]")
    run("ride @s dismount")                                  # it sits on nothing
    run(f"ride @s mount {name_b}")                           # a player carries nobody...
    run("ride @s mount @s")                                  # ...itself neither: that is asked first
    # (Not of a selector: the node has no custom suggestions, so a client makes those by itself and asks nobody -
    # ClientboundCommandsPacket.createEntry. A vanilla server would answer; this one has none to give.)
    for line in ("/ride @s ", "/ride @s m", "/ride @s dismount "):
        step(f"suggestions: {line!r}", lambda line=line: a.suggest(line))
    still = "NoAI:1b,NoGravity:1b,Silent:1b"
    for kind, z in (("pig", 3), ("chicken", 5), ("cow", 7)):
        run(f'summon {kind} ~ ~ ~{z} {{Tags:["ridden","{kind}"],Rotation:[0f,0f],{still}}}')
    pig, hen, cow = (f"@e[tag={kind},limit=1]" for kind in ("pig", "chicken", "cow"))
    run(f"ride {hen} mount {pig}")
    run(f"ride {hen} mount {pig} again")
    run(f"ride {hen} mount {pig}")                           # it does already
    run(f"ride {hen} mount {cow}")                           # it sits on another
    run(f"ride {pig} mount {hen}")                           # who sits on it
    run(f"ride {pig} mount {pig}")
    run(f"ride {cow} mount {pig}")                           # there is no room for two: all the same
    run(f"data get entity {pig} Passengers[0].id")
    run(f"data get entity {pig} Passengers[1].id")
    run(f"data get entity {pig} Passengers[2]")
    run(f"data get entity {hen} Pos")                        # (its own height, and the pig's x and z)
    run(f"ride @s mount {pig}")                              # A itself: in front of them
    run(f"data get entity {pig} Passengers[0].id")           # (no player is in anybody's tag)
    run("data get entity @s RootVehicle.Entity.id")
    run(f"ride {name_b} mount {pig}")
    run("data get entity @s RootVehicle.Entity.id")          # what two players ride is neither's
    run(f"ride {name_b} dismount")
    run("ride @s dismount")
    run("ride @s dismount")
    run(f"tp {pig} ~ ~ ~4")                                  # who sits on it goes along...
    run(f"data get entity {hen} Pos")
    run(f"tp {hen} ~2 ~ ~4")                                 # ...and gets off, if it is sent itself
    run(f"ride {hen} dismount")
    run(f"ride {cow} dismount")
    run("summon marker ~ ~ ~3 {Tags:[\"ridden\",\"marker\"]}")
    run(f"ride {hen} mount @e[tag=marker,limit=1]")          # what carries nobody (Entity.couldAcceptPassenger)
    run("kill @e[tag=ridden]", ticks=22)
    # Whom a tag names: each on whom it is named for, nobody of what is no entity, no monster in peace; and nobody at all if one is here.
    run(f'summon pig ~ ~ ~3 {{Tags:["ridden","pig"],{still},Passengers:[{{id:"minecraft:chicken",{still},Passengers:[{{id:"minecraft:bat",{still}}}]}},'
        f'{{id:"minecraft:no_such_thing",{still}}},{{id:"minecraft:zombie",{still}}},{{id:"minecraft:cow",{still}}}]}}')
    for path in ("Passengers[0].id", "Passengers[0].Passengers[0].id", "Passengers[1].id", "Passengers[2].id"):
        run(f"data get entity {pig} {path}")
    run("kill @e[tag=ridden]", ticks=22)
    run("kill @e[type=chicken,distance=..10]", ticks=22)
    run("kill @e[type=bat,distance=..10]")
    run("kill @e[type=cow,distance=..10]", ticks=22)
    run(f'summon pig ~ ~ ~3 {{Tags:["ridden","pig"],{still},Passengers:5}}')
    run(f"data get entity {pig} Passengers")
    run(f'summon chicken ~ ~ ~5 {{Tags:["ridden"],{still},UUID:[I;5,6,7,8]}}')
    run(f'summon cow ~ ~ ~7 {{Tags:["ridden","cow"],{still},Passengers:[{{id:"minecraft:pig",{still}}},{{id:"minecraft:chicken",UUID:[I;5,6,7,8]}}]}}')
    run(f"data get entity {cow} Health")
    run("ride 00000005-0000-0006-0000-000700000008 mount " + pig)      # by its UUID
    run("kill @e[tag=ridden]", ticks=22)

    section("nbt")
    # (What A carries by now depends on which of the dropped items flew its way: what it holds
    # from here on is put there.)
    step("A takes a diamond in hand, three stones beside it", lambda: (a.give(36, "kDiamond", 1), a.give(37, "kStone", 3), a.select(0)))
    run("setblock ~ ~ ~2 chest")
    run("data get block ~ ~ ~2")
    run("data get block ~ ~ ~2 Items")
    run("data get block ~ ~ ~2 x")
    run("data get block ~ ~ ~2 x 2.5")
    run("data get block ~ ~ ~2 y 0.125")
    run("data get block ~ ~ ~2 id")
    run("data get block ~ ~ ~2 Items[0]")             # nothing there
    run("data get block ~ ~ ~2 nope.deeper")
    run("data get block ~ ~ ~2 id 2")                 # not a number
    run("data get block ~ ~ ~2 {x:1}")                # the root does not match
    run("data get block ~ ~ ~2 {components:{}}.id")
    run("data get block ~ ~ ~3")                      # no block entity
    run("data get block ~ 5000 ~")
    run("setblock ~ ~ ~2 furnace")
    run("data get block ~ ~ ~2")
    run("data get block ~ ~ ~2 speed_multiplier 3")
    run("data get block ~ ~ ~2 RecipesUsed")
    run("setblock ~ ~ ~2 air")
    # A block entity out of a tag: what is wrong in it is left out (a slot that is none - 300 is
    # the byte 44 -, an item that is none, a hundred of something, an entry no chest has).
    chest = ('chest{CustomName:"Loot",lock:{items:"stick"},foo:1b,components:{rarity:"rare",nope:1},Items:['
             '{Slot:3b,id:"stone",count:5},{Slot:300,id:"dirt"},{Slot:1b,id:"diamond_sword",components:{damage:7}},'
             '{Slot:2b,id:"nope"},{Slot:4b,id:"apple",count:100},{id:"dirt",count:2}]}')
    run("setblock ~ ~ ~2 " + chest)
    run("data get block ~ ~ ~2")
    run("data get block ~ ~ ~2 Items")
    run("setblock ~ ~ ~2 " + chest)                   # the same again: nothing changed

    def click_chest() -> None:
        a.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(ox, oy, oz + 2) + mc.varint(1) + struct.pack(">fff", 0.5, 1.0, 0.5) +
                 b"\x00\x00" + mc.varint(900))
    step("A clicks the chest, a diamond in hand: it is locked", click_chest)
    step("A clicks it with a stick: its name on the menu", lambda: (a.give(36, "kStick", 1), click_chest()), ticks=8)
    step("A closes it and takes the diamond again", lambda: (a.c.send("container_close", mc.varint(1)), a.give(36, "kDiamond", 1)))
    run("setblock ~ ~ ~2 chest{CustomName:{text:\"J\",color:\"red\"},lock:{}}")
    run("data get block ~ ~ ~2")
    run("setblock ~ ~ ~2 chest{CustomName:5,lock:{count:{min:5,max:1}},components:\"x\",Items:{}}")   # all of it wrong
    run("data get block ~ ~ ~2")
    run("setblock ~ ~ ~2 furnace{lit_total_time:1600s,cooking_total_time:\"x\",speed_multiplier:2,"
        "RecipesUsed:{\"minecraft:iron_ingot\":3},Items:[{Slot:2b,id:\"iron_ingot\",count:3}],CustomName:\"Hot\"}")
    run("data get block ~ ~ ~2")
    run("setblock ~ ~ ~2 stone{a:1}")                 # no block entity: the tag is nobody's
    run("setblock ~ ~ ~2 chest{")
    run("setblock ~ ~ ~2 chest{a:}")
    run("fill ~ ~ ~2 ~2 ~ ~2 barrel{Items:[{Slot:0b,id:\"apple\"}],CustomName:\"B\"}")
    run("data get block ~1 ~ ~2")
    run("setblock ~1 ~ ~2 barrel")                    # the barrel it was, with what it held: nothing changed
    run("setblock ~1 ~ ~2 barrel[facing=up]")         # another state of the same block: it keeps its block entity
    run("data get block ~1 ~ ~2 Items")
    run("setblock ~1 ~ ~2 air")
    run("setblock ~1 ~ ~2 barrel")
    run("fill ~ ~ ~2 ~2 ~ ~2 stone replace barrel{Items:[{id:\"minecraft:apple\"}]}")   # two of the three
    run("fill ~ ~ ~2 ~2 ~ ~2 dirt replace #minecraft:planks{a:1}")                       # no block entity among them
    run("fill ~ ~ ~2 ~2 ~ ~2 air")
    run("data get entity @s Pos")
    run("data get entity @s Pos[0] 2")
    run("data get entity @s Pos[-1]")
    run("data get entity @s Pos[]")                   # more than one
    run("data get entity @s Pos[3]")
    run("data get entity @s Rotation")
    run("data get entity @s OnGround")
    run("data get entity @s UUID")
    run("data get entity @s UUID[1]")
    run("data get entity @s SelectedItem")
    run("data get entity @s SelectedItem.id")
    run("data get entity @s SelectedItem.count 0.5")
    run("data get entity @s Inventory[0]")
    run("data get entity @s Inventory[{Slot:1b}].id")
    run("data get entity @s {OnGround:1b}.Air")
    run("data get entity @s foo.bar")
    run("data get entity @a")
    run("data get entity Nobody")
    run(f"data get entity {name_b} Pos")
    run("summon armor_stand ~ ~ ~3")
    run("data get entity @e[type=armor_stand,distance=..10,limit=1]")          # whole: compared by its keys
    run("data get entity @e[type=armor_stand,distance=..10,limit=1] Pos")
    run("kill @e[type=armor_stand,distance=..10]")
    run("summon pig ~ ~ ~3")
    run("data get entity @e[type=pig,distance=..10,limit=1]")
    run("kill @e[type=pig,distance=..10]")
    run("data get entity @s")
    run("summon tnt ~ ~ ~3")                          # (its fuse is a matter of when one asks)
    run("data get entity @e[type=tnt,distance=..10,limit=1] block_state")
    run("kill @e[type=tnt,distance=..10]")
    run("summon falling_block ~ ~40 ~3")              # sand, on its way down for two seconds
    run("data get entity @e[type=falling_block,distance=..50,limit=1] BlockState")
    run("data get entity @e[type=falling_block,distance=..50,limit=1] DropItem")
    run("data get entity @e[type=falling_block,distance=..50,limit=1] FallHurtMax 0.5")
    run("kill @e[type=falling_block,distance=..50]")
    run("data get storage probe:nothing")
    run("data get storage probe:nothing a")
    run("data get storage nothing")
    run("data get storage Bad:Id")
    run("data get storage probe:nothing a..b")
    run("data get storage probe:nothing a[")
    run("data get storage probe:nothing a[x]")
    run("data get storage probe:nothing a[1")
    run("data get storage probe:nothing a.{b:1}")
    run("data get storage probe:nothing a{b:1}.c")
    run("data get storage probe:nothing \"a key\".'b'[{c:1}][0][]")
    run("data get storage probe:nothing {a:1")
    run("data get storage probe:nothing {} 1")
    run("data get")
    run("data get block")
    run("tp @s[nbt={OnGround:1b}] ~ ~ ~")
    run("tp @s[nbt={OnGround:0b}] ~ ~ ~")             # nobody
    run("tp @s[nbt=!{OnGround:0b}] ~ ~ ~")
    run("tp @s[nbt={Pos:[]}] ~ ~ ~")                  # an empty list asks for an empty one
    run(f"tp @s[nbt={{Pos:[{oy}.0d]}}] ~ ~ ~")        # a list asks for its elements, anywhere
    run("tp @s[nbt={SelectedItem:{id:\"minecraft:diamond\"}}] ~ ~ ~")
    run("tp @a[nbt={},limit=1] ~ ~ ~")
    run("tp @s[nbt=5] ~ ~ ~")
    run("tp @s[nbt={a:}] ~ ~ ~")
    # ---- signs: where one stands, hangs on a wall or from a ceiling; its editor; dye, ink, wax;
    # what holds it; one out of a tag. A looks south (the yaw it is put at), from the block's middle.
    section("signs")
    run("tp @s ~ ~ ~ 0 0")
    use_seq = [1000]

    def use(dx: int, dy: int, dz: int, face: int) -> None:
        use_seq[0] += 1
        a.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(ox + dx, oy + dy, oz + dz) + mc.varint(face) +
                 struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(use_seq[0]))

    def write(dx: int, dy: int, dz: int, lines: list, front: bool = True) -> None:
        a.c.send("sign_update", mc.pack_block_pos(ox + dx, oy + dy, oz + dz) + b"".join(mc.mc_str(line) for line in lines) +
                 mc.varint(1 if front else 0))

    step("A places a sign on the ground, two blocks ahead", lambda: (a.give(36, "kOakSign", 8), use(0, -1, 2, 1)), ticks=8)
    step("A writes on it", lambda: write(0, 0, 2, ["Hello", "\u00a7cred?", "", "x" * 40]))
    step("A writes on it again: nobody may", lambda: write(0, 0, 2, ["again", "", "", ""]))
    run("data get block ~ ~ ~2")
    step("A clicks it with an empty hand: the editor", lambda: (a.give(36, None), use(0, 0, 2, 2)), ticks=8)
    step("A writes two lines", lambda: write(0, 0, 2, ["Hello", "world", "", ""]))
    step("A dyes it red", lambda: (a.give(36, "kRedDye", 1), use(0, 0, 2, 2)), ticks=8)
    step("A dyes it red again: the editor instead", lambda: use(0, 0, 2, 2), ticks=8)
    step("A makes it glow", lambda: (a.give(36, "kGlowInkSac", 1), use(0, 0, 2, 2)), ticks=8)
    step("A takes the glow off", lambda: (a.give(36, "kInkSac", 1), use(0, 0, 2, 2)), ticks=8)
    step("A waxes it", lambda: (a.give(36, "kHoneycomb", 1), use(0, 0, 2, 2)), ticks=8)
    step("A clicks the waxed sign with an empty hand", lambda: (a.give(36, None), use(0, 0, 2, 2)), ticks=8)
    step("A dyes the waxed sign: nothing", lambda: (a.give(36, "kBlueDye", 1), use(0, 0, 2, 2)), ticks=8)
    run("data get block ~ ~ ~2")
    run("setblock ~1 ~ ~1 stone")
    step("A places a sign against the stone's west side", lambda: (a.give(36, "kOakSign", 8), use(1, 0, 1, 4)), ticks=8)
    run("setblock ~ ~2 ~1 stone")
    step("A hangs a sign under a block", lambda: (a.give(36, "kOakHangingSign", 8), use(0, 2, 1, 0)), ticks=8)
    run("setblock ~1 ~ ~1 air")                      # what the wall sign hung on
    run("setblock ~ ~2 ~1 air")                      # ...and what the hanging one hung from
    run("setblock ~ ~-1 ~2 air")                     # ...and what the first one stood on
    run("setblock ~ ~-1 ~2 grass_block")
    run("setblock ~ ~ ~2 oak_sign[rotation=4]{front_text:{messages:[\"a\",{text:\"b\",color:\"red\"},\"\",\"\"],color:\"blue\"},"
        "is_waxed:1b,back_text:{messages:[\"only three\",\"\",\"\"]},foo:1}")
    run("data get block ~ ~ ~2")
    run("setblock ~ ~ ~2 air")
    run("setblock ~ ~ ~2 oak_sign{front_text:{messages:[{text:\"x\",click_event:{action:\"run_command\",command:\"say hi\"}},"
        "\"\",\"\",\"\"]}}")
    step("A clicks a sign with a command on it: not allowed", lambda: (a.give(36, None), use(0, 0, 2, 2)), ticks=8)
    run("setblock ~ ~ ~2 air")
    run("setblock ~ ~ ~2 oak_wall_sign")             # nothing behind it: it is set all the same
    run("setblock ~ ~ ~2 air")
    step("A takes its diamond again", lambda: a.give(36, "kDiamond", 1))

    # ---- spawn eggs: where what an egg makes appears - on top of the block that was clicked,
    # beside it, into a plant, down on a slab or a fence - with the stack's name and the egg's own
    # tag on it; and the middle click on a mob, which gives its egg. The mobs are ones a flat world
    # does not make by itself (EGG_KINDS); and no step lets a tick pass while one is there, so no
    # goal of vanilla's moves or turns it before it is asked where it is (data get) and killed.
    # (Nor one that does something while it dies, as vanilla's do for twenty ticks: a snow golem
    # leaves snow.) What Mob.finalizeSpawn draws - its variant, whether it is left-handed - and the
    # sound a mob makes as it appears are not compared here (docs/architecture.md, "Spawn eggs"; the
    # sound is, in mob_probe.py's part eggs).
    section("eggs")
    run("tp @s ~ ~ ~ 0 0")
    egg_seq = [2000]

    def egg_on(dx: int, dy: int, dz: int, face: int) -> None:
        egg_seq[0] += 1
        a.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(ox + dx, oy + dy, oz + dz) + mc.varint(face) +
                 struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(egg_seq[0]))

    def hatch(name: str, egg: str | None, dx: int, dy: int, dz: int, face: int, kind: str, paths=("Pos", "Rotation[1]")) -> None:
        """A uses an egg (an item, or None: what /give put in its hand) on a face of a block; what came
        of it is asked for, then killed."""
        step(name, lambda: ((a.give(36, egg) if egg else None), egg_on(dx, dy, dz, face)), ticks=0)
        for path in paths:
            run(f"data get entity @e[type={kind},limit=1,sort=nearest] {path}", ticks=0)
        run(f"kill @e[type={kind}]", ticks=0)

    def given(line: str) -> None:
        # (Two steps: vanilla runs a command as a task of its own, ahead of a packet read in the same loop.)
        step("A empties its hand", lambda: a.give(36, None), ticks=0)
        step("A's hand: " + line, lambda: a.say("give @s " + line), ticks=0)

    def last_shown(kind: str) -> int:
        """The id of the last entity of this kind that A was shown: each server's own."""
        etype = mc.ENTITY_TYPE[kind]
        for name, hexdata in reversed(a.log):
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(hexdata))
                eid = r.varint()
                r.take(16)
                if r.varint() == etype:
                    return eid
        raise SystemExit(f"A was shown no {kind}")

    hatch("A's egg on top of the grass", "kPolarBearSpawnEgg", 0, -1, 3, 1, "polar_bear")
    run("setblock ~-2 ~ ~4 stone", ticks=0)
    hatch("...against the east side of a stone", "kPolarBearSpawnEgg", -2, 0, 4, 5, "polar_bear")
    run("setblock ~ ~ ~4 stone_slab", ticks=0)
    hatch("...on top of a bottom slab", "kPolarBearSpawnEgg", 0, 0, 4, 1, "polar_bear")
    run("setblock ~1 ~ ~3 oak_fence", ticks=0)
    hatch("...on top of a fence", "kPolarBearSpawnEgg", 1, 0, 3, 1, "polar_bear")
    run("setblock ~-1 ~ ~3 short_grass", ticks=0)
    hatch("...into a plant", "kPolarBearSpawnEgg", -1, 0, 3, 1, "polar_bear")
    run("setblock ~2 ~ ~5 stone", ticks=0)
    run("setblock ~2 ~1 ~5 stone", ticks=0)
    hatch("an iron golem beside a pillar it overlaps", "kIronGolemSpawnEgg", 1, -1, 5, 1, "iron_golem")
    given('polar_bear_spawn_egg[custom_name="Ursa",custom_data={a:1}]')
    hatch("an egg with a name and custom data", None, 0, -1, 3, 1, "polar_bear", ("CustomName", "data"))
    given('polar_bear_spawn_egg[custom_data={a:1},entity_data={id:"minecraft:polar_bear",NoAI:1b,Rotation:[90f,0f],'
          'data:{b:2},Tags:["egg"]}]')
    hatch("an egg with a tag of its own", None, 0, -1, 3, 1, "polar_bear", ("Rotation", "NoAI", "data", "Tags"))
    given(f'polar_bear_spawn_egg[entity_data={{id:"minecraft:polar_bear",Pos:[{ox + 2}.5d,-55d,{oz + 3}.5d]}}]')
    hatch("an egg whose tag says where", None, 0, -1, 3, 1, "polar_bear")
    given('polar_bear_spawn_egg[entity_data={id:"minecraft:iron_golem"}]')
    hatch("an egg that names another type", None, 0, -1, 3, 1, "iron_golem")
    given("polar_bear_spawn_egg[!entity_data]")
    hatch("an egg that names none", None, 0, -1, 3, 1, "polar_bear")
    if wanted():    # (the world is peaceful, where a monster's egg makes nothing: EntityType.canSpawn)
        type_on_console("difficulty easy")
    hatch("a creeper's egg", "kCreeperSpawnEgg", 0, -1, 3, 1, "creeper")
    if wanted():
        type_on_console("difficulty peaceful")
    hatch("a creeper's egg in peace", "kCreeperSpawnEgg", 0, -1, 3, 1, "creeper")
    # An egg used on no block (use_item -> SpawnEggItem.use): a look that a source of water stops
    # makes the mob in the water, at the block's bottom; one that meets a block holding water makes none.
    def egg_at(yaw: float, pitch: float) -> None:
        egg_seq[0] += 1
        a.c.send("use_item", mc.varint(0) + mc.varint(egg_seq[0]) + struct.pack(">ff", yaw, pitch))

    run("setblock ~ ~ ~2 water", ticks=0)
    step("A's egg at a source of water", lambda: (a.give(36, "kPolarBearSpawnEgg"), egg_at(0.0, 20.0)), ticks=0)
    for path in ("Pos", "Rotation[1]"):
        run(f"data get entity @e[type=polar_bear,limit=1,sort=nearest] {path}", ticks=0)
    run("kill @e[type=polar_bear]", ticks=0)
    step("a creeper's egg at a source of water, in peace", lambda: (a.give(36, "kCreeperSpawnEgg"), egg_at(0.0, 20.0)),
         ticks=0)
    run("data get entity @e[type=creeper,limit=1,sort=nearest] Pos", ticks=0)
    step("...and into the air", lambda: (a.give(36, "kPolarBearSpawnEgg"), egg_at(0.0, -60.0)), ticks=0)
    run("data get entity @e[type=polar_bear,limit=1,sort=nearest] Pos", ticks=0)
    run("setblock ~ ~ ~2 oak_slab[waterlogged=true]", ticks=0)
    step("...at a slab that holds water", lambda: egg_at(0.0, 20.0), ticks=0)
    run("data get entity @e[type=polar_bear,limit=1,sort=nearest] Pos", ticks=0)
    run("tp @s ~ ~ ~ 0 0", ticks=0)
    run("setblock ~ ~ ~2 air", ticks=0)
    # The middle click: a mob's egg, an armor stand's item, into a hand that is empty.
    step("A's egg on the grass again", lambda: (a.give(36, "kPolarBearSpawnEgg"), egg_on(0, -1, 3, 1)), ticks=0)
    step("A picks the polar bear", lambda: (a.give(36, None), a.c.send("pick_item_from_entity",
                                                                       mc.varint(last_shown("kPolarBear")) + b"\x00")), ticks=0)
    run("kill @e[type=polar_bear]", ticks=0)
    run("summon armor_stand ~ ~ ~3", ticks=0)
    step("A picks the armor stand", lambda: (a.give(36, None), a.c.send("pick_item_from_entity",
                                                                        mc.varint(last_shown("kArmorStand")) + b"\x00")), ticks=0)
    run("kill @e[type=armor_stand]", ticks=0)
    for block in ("~-2 ~ ~4", "~ ~ ~4", "~1 ~ ~3", "~-1 ~ ~3", "~2 ~ ~5", "~2 ~1 ~5"):
        run(f"setblock {block} air", ticks=0)
    step("A takes its diamond again", lambda: a.give(36, "kDiamond", 1))

    section("tellraw")
    run("tellraw @s \"quoted\"")
    run("tellraw @s 'single'")
    run("tellraw @s bare")
    run("tellraw @a {text:\"to all\",color:\"red\"}")
    run("tellraw @s [\"a\",{text:\"b\",bold:true},{text:'c',italic:1b}]")
    run("tellraw @s {translate:\"chat.type.text\",with:[\"x\",{text:\"y\",color:\"#12AB34\"}]}")
    run("tellraw @s {text:\"\\u0041\\x42\\U00000043\\s\\\"\\'\\\\\"}")
    run("tellraw @s {text : 'spaced' , }")
    run("tellraw @s {\"text\":\"json too\"}")
    run(f"tellraw {name_b} \"for B\"")
    run("tellraw Nobody \"x\"")
    run("tellraw @s")
    for wrong in ("{text:\"a\"", "\"abc", "'abc", "\"a\\qb\"", "\"\\u12\"", "\"\\U00110000\"", "\"\\N{nope}\"",
                  "[300b]", "[70000s]", "[2147483648]", "[9223372036854775808L]", "[0x1FFFFFFFF]", "[0x1FFFFFFFFi]",
                  "[256ub]", "[65536us]", "[4294967296ui]", "[18446744073709551616uL]", "[-1ub]", "[-0x1i]",
                  "[0x100000000si]", "[1__0]", "[_1]", "[1_]", "[0x]", "[0b]", "[0b2]", "007", "[1e999]", "[1e999f]",
                  "[.]", "-", "+", "{\"\":\"x\"}", "{a:1,}x", "{a:}", "{:1}", "{a 1}", "[1,,2]", "[B;1s]", "[I;1L]",
                  "[L;a]", "[B;1.5]", "bool(a)", "uuid(zz)", "uuid(1)", "nope(1,2)", "bool()", "{a:1}}", "[1 2]",
                  "{a:[1,{b:\"c}]}"):
        run("tellraw @s " + wrong)

    # ---- sounds
    section("sounds")
    run("playsound minecraft:block.note_block.harp")
    run("playsound block.note_block.harp block @a ~ ~ ~ 0.5 2")
    run(f"playsound some:thing voice {name_b} ~ ~500 ~")            # too far
    run(f"playsound some:thing voice {name_b} ~ ~500 ~ 1 1 0.25")   # ...but with a least volume
    run("playsound block.note_block.harp master @a ~ ~ ~ 3")
    run("playsound block.note_block.harp master @a ~ ~ ~ 1 5")
    run("stopsound @a")
    run("stopsound @a music")
    run("stopsound @a * minecraft:block.note_block.harp")
    run(f"stopsound {name_b} block block.note_block.harp")

    # ---- talking: what is typed into the chat, and the commands that say something
    section("talking")
    def says(text: str, bot=a):
        step(("" if bot is a else "B ") + "says: " + text[:40], lambda: bot.chat(text))

    def signed(command: str, bot=a):
        step(("" if bot is a else "B: ") + "/" + command[:60] + " (as a client sends it)", lambda: bot.say_signed(command))

    def on_console(line: str):
        if not wanted():
            return
        mark_a, mark_b = len(a.log), len(b.log)
        type_on_console(line)
        steps.append({"step": "console: " + line, "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:]})

    says("hello")
    says("hello back", b)
    says("x" * 256)
    says("a \u00e4 \u4e16 \U0001F600 z")
    signed("me waves")
    run("me waves")                                   # a plain chat_command: said for A, by nobody
    signed("me waves at @a", b)                       # B may not use selectors
    signed("say hello @s and @a")
    run("say hello @s and @a")
    signed("say a@b @ @x @")
    signed("say hi @e[type=nothing]")
    signed("say hi @e[type=armor_stand,distance=..2]")   # nobody: an empty name
    signed("say " + "x" * 257)
    signed("say " + "x" * 256)
    run("say hi", b)                                  # not a command to B
    signed(f"msg {name_b} psst")
    signed(f"tell {name_a} what", b)
    signed("w @a all of you")
    run(f"msg {name_b} not signed")
    signed("msg Nobody hi")
    signed("msg @s")
    signed("teammsg hi")
    signed("tm hi", b)
    on_console("say console here, @a")
    on_console("me yawns")
    on_console(f"msg {name_b} you there?")
    on_console("teammsg hi")
    # B shows system messages only, then nothing, then everything again.
    step("B: system messages only", lambda: b.chat_visibility(1))
    says("can B read this?")
    says("B says this", b)
    run("list", b)
    step("B: chat hidden", lambda: b.chat_visibility(2))
    says("and this?")
    says("B says that", b)
    run("list", b)
    signed(f"msg {name_b} hidden?")
    step("B: chat shown", lambda: b.chat_visibility(0))
    says("B is back")
    # Somebody comes and goes: what the others read, and what it reads itself.
    if wanted():
        mark_a, mark_b = len(a.log), len(b.log)
        c = Prober(port, name_c)
        c.begin(lock)
        lock.step(2)
        c.chat("just passing")
        lock.step(2)
        lock.leave(c)
        c.c.close()
        lock.step(2)
        steps.append({"step": "C joins, says something and leaves", "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:], "C": c.log})

    section("time")
    # ---- the time: the world's clocks. The overworld's is stopped first, so that it is where
    # each command puts it; the end's runs on.
    run("time pause")
    run("time pause")
    run("time set 1000")
    run("time set 1000")
    run("time set 50s")
    run("time set day")                               # it is that time already
    run("time set noon")
    run("time set minecraft:night")
    run("time set day")                               # tomorrow's
    run("time set teatime")
    run("time set -5")                                # no time: a time marker of that name
    run("time set 12:30")
    run("time set 1x")
    run("time set -5D")
    run("time set")
    run("time")
    run("time add 2s")
    run("time add -1d")
    run("time add -100000")
    run("time add 0.5")
    run("time set 3.5d")
    run("time add 6000")
    run("time query time")
    run("time query day")
    run("time query day repetition")
    run("time query minecraft:moon")
    run("time query early_game repetition")
    run("time query villager_schedule")
    run("time query week")
    run("time query gametime")
    run("time of the_end query day")
    run("time of the_end set noon")
    run("time of minecraft:overworld query time")
    run("time of nowhere pause")
    run("time of the_end query gametime")
    run("time rate 2.5")
    run("time rate 2.5")
    run("time rate 1001")
    run("time rate 0")
    run("time rate 1")
    run("time set day", b)                            # not a command to B
    for line in ("/time set ", "/time set n", "/time set mid", "/time set MID", "/time set minecraft:", "/time set minecraft:noon",
                 "/time set 5", "/time set 0", "/time set 1.5d", "/time set x", "/time add 7", "/time query ", "/time query d",
                 "/time query t", "/time of the_end set ", "/time of the_end query ", "/time of overworld set n", "/time ",
                 "/time q", "/time set", "time set n"):
        step("A asks what could follow: " + line, lambda line=line: a.suggest(line), ticks=3)
    step("B asks what could follow: /time set ", lambda: b.suggest("/time set "), ticks=3)
    step("A asks twice in one tick", lambda: a.suggest("/time set d", "/time set m"), ticks=3)
    run("time resume")                                # as it was: running, at its own rate
    run("time resume")

    section("tick")
    # ---- /tick: how fast the game ticks, a game that stands still, its steps, a sprint. In this
    # part the game is A's to freeze and to run: a step lets no ticks pass by itself, only loops
    # of the server (pace.py), and the console says first that the game runs and last that it
    # stands again. The game time is asked for while it stands: how far it has come since it
    # was last asked is compared.
    def on_tick_console(line: str) -> None:
        if not wanted():
            return
        mark_a, mark_b = len(a.log), len(b.log)
        type_line(line)
        lock.sync()
        steps.append({"step": "console: " + line, "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:]})

    def tick(command: str, bot=a, loops: int = 0, until=None):
        step(("" if bot is a else "B: ") + "/" + command, lambda: bot.say(command), ticks=0, loops=loops, until=until)

    def reported(log: list) -> bool:    # the server's account of a sprint, when it has ended
        return any(kind == "system_chat" and b"commands.tick.sprint.report" in bytes.fromhex(data) for kind, data in log)

    on_tick_console("tick unfreeze")
    tick("tick query")
    tick("tick rate 40")                              # (the next mark sets it back: a mark is a `tick rate`)
    tick("tick rate 0.5")
    tick("tick rate 10001")
    tick("tick rate")
    tick("tick step")                                 # only a frozen game steps
    tick("tick step stop")
    tick("tick sprint stop")
    tick("tick freeze")
    step("the game time, to count from", lambda: a.say("time query gametime"), ticks=0)
    tick("tick freeze")                               # again: said again
    tick("time query gametime")                       # it stands
    tick("tick query")
    tick("tick step 3", loops=6)
    tick("time query gametime")
    tick("tick step stop")                            # they are done
    tick("tick step", loops=4)
    tick("time query gametime")
    tick("tick step 0")
    tick("tick step -1")
    tick("tick step 5x")
    tick("tick sprint 0")
    tick("tick sprint")
    tick("tick sprint 50", until=reported)            # ...and the server's report of it
    tick("time query gametime")                       # one tick more than was asked: the one that left the freeze
    tick("tick step 1d")
    tick("tick step stop")
    # Sprints long enough that no server is through with them before the next line. (Vanilla
    # runs a line of chat as a task of its server thread, between two ticks - and while it
    # sprints, not before the fourth tick after: such a line is given the loops.)
    tick("tick sprint 100d")
    tick("tick query", loops=6)
    tick("tick sprint stop", loops=6)
    tick("tick sprint 100d")
    tick("tick sprint 5", until=reported)             # in place of the other: what was before is a sprint now
    tick("tick sprint 100d")
    tick("tick freeze", loops=6)                      # ends it too
    tick("tick unfreeze")
    tick("tick unfreeze")
    tick("tick")
    tick("tick nonsense")
    tick("tick freeze", b)                            # not a command to B
    for line in ("/tick ", "/tick rate ", "/tick rate 2", "/tick rate 3", "/tick step ", "/tick step 1", "/tick step 5",
                 "/tick sprint ", "/tick sprint 6", "/tick sprint 1", "/tick s"):
        step("A asks what could follow: " + line, lambda line=line: a.suggest(line), ticks=0)
    on_tick_console("tick freeze")

    # ---- how far a packet takes a player (ServerGamePacketListenerImpl.handlePlayerPositionChange, "moved too quickly!"), which
    # is asked only while the game runs: ten blocks from where its tick on the server began and no quarter more, thirteen in two
    # packets, and any way at all where the game rule says so or the game stands still. B says where it is, is told where it is
    # to be if that was too far, and A asks where it is. (It flies, high over what the other sections left there: how fast it goes
    # by the server's own idea, which counts, is nought.)
    section("quick")
    qx, qy, qz = ox + 2.5, oy + 40.0, oz + 0.5

    def b_says(what: str, *places: tuple) -> None:
        packets = [p for dx, dz in places for p in (
            ("move_player_pos_rot", struct.pack(">dddffB", qx + dx, qy, qz + dz, 90.0, 10.0, 0)), ("client_tick_end",))]
        step(what, lambda: b.c.send_together(*packets), ticks=0, loops=4)
        tick(f"data get entity {name_b} Pos")
        tick(f"data get entity {name_b} Rotation")

    on_tick_console("tick unfreeze")
    step("B flies", lambda: b.c.send("player_abilities", b"\x02"), ticks=0, loops=2)
    tick(f"tp {name_b} {qx} {qy} {qz} 0 0", loops=4)
    b_says("B goes ten blocks", (8.0, 6.0))
    tick(f"rotate {name_b} 0 0", loops=2)
    b_says("...and ten and a quarter back: it is put where it was, turned as it was", (-0.25, 0.0))
    b_says("...and ten", (0.0, 0.0))
    b_says("B goes thirteen blocks in two packets", (5.2, 3.9), (10.4, 7.8))
    b_says("...and back in one: it is put where it was", (0.0, 0.0))
    tick("gamerule minecraft:player_movement_check false")
    b_says("...and nobody asks", (0.0, 0.0))
    tick("gamerule minecraft:player_movement_check true")
    b_says("...and somebody does", (10.4, 7.8))
    on_tick_console("tick freeze")
    b_says("the game stands still, and nobody asks", (10.4, 7.8))
    step("B flies no more", lambda: b.c.send("player_abilities", b"\x00"), ticks=0, loops=2)
    run(f"tp {name_b} {ox + 2} {oy} {oz}")

    # ---- who glides (Player.tryToStartFallFlying, startFallFlying; LivingEntity.updateFallFlying, stopFallFlying): a flag of it,
    # by which its own client goes as anybody does who sees it. B puts on wings and asks for it in the air, lets go of the key it
    # ran with, asks a second time - which ends it -, and a third, says that it stands, and asks for it on the ground.
    section("glide")

    def b_asks(what: str, action: int) -> None:
        step(what, lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(action) + mc.varint(0)), ticks=0, loops=4)

    def b_is_up(what: str, high: float, ground: int) -> None:
        step(what, lambda: b.c.send_together(("move_player_pos", struct.pack(">dddB", ox + 2.5, oy + high, oz + 0.5, ground)),
                                             ("client_tick_end",)), ticks=0, loops=4)

    START_SPRINTING, STOP_SPRINTING, START_FALL_FLYING = 1, 2, 6        # ServerboundPlayerCommandPacket.Action
    step("B puts on an elytra", lambda: b.give(6, "kElytra"), ticks=0, loops=4)
    run(f"tp {name_b} {ox + 2.5} {oy + 48} {oz + 0.5} 0 0")
    b_is_up("B is in the air", 48.0, 0)
    b_asks("B runs", START_SPRINTING)
    b_asks("B asks for a glide", START_FALL_FLYING)
    b_asks("B runs no more, and glides on", STOP_SPRINTING)
    b_is_up("...and down by a block", 47.0, 0)
    run(f"data get entity {name_b} FallFlying")
    b_asks("B asks for it again, which ends it", START_FALL_FLYING)
    b_asks("...and once more", START_FALL_FLYING)
    b_is_up("B says that it stands", 46.0, 1)
    b_asks("B asks for it there, and is told that it does not", START_FALL_FLYING)
    step("B takes the elytra off", lambda: b.give(6, None), ticks=0, loops=4)
    run(f"tp {name_b} {ox + 2} {oy} {oz}")

    # ---- game modes: /gamemode, /defaultgamemode, the switcher (F3 + F4)
    section("gamemode")
    run("gamemode survival")
    run("gamemode survival")                          # that already: nothing, and nothing said
    run("data get entity @s abilities")
    run("data get entity @s playerGameType")
    run("data get entity @s previousPlayerGameType")
    run("gamemode spectator")                         # B sees it turn invisible...
    step("A, a spectator, moves a little: B is shown it no more", lambda: a.move(dx=0.25, ground=False))
    run("data get entity @s abilities")
    # The camera (handleSpectatorAction, ServerPlayer.setCamera): B's eyes, its own again when it
    # sneaks, and when it is a spectator no more.
    sneak = lambda on: a.c.send("player_input", bytes([0x20 if on else 0]))  # noqa: E731
    step("A looks through B", lambda: a.c.send("spectator_action", mc.varint(b.entity_id + 1)))
    step("...and through B again: nothing", lambda: a.c.send("spectator_action", mc.varint(b.entity_id + 1)))
    step("A sneaks: its own eyes", lambda: sneak(True))
    step("A stands up; it clicks nothing, and something that is not there",
         lambda: (sneak(False), a.c.send("spectator_action", mc.varint(0)), a.c.send("spectator_action", mc.varint(99999))))
    step("A goes to B (teleport_to_entity)", lambda: a.c.send("teleport_to_entity", bytes.fromhex(mc.offline_uuid(name_b))))
    step("A looks through B once more", lambda: a.c.send("spectator_action", mc.varint(b.entity_id + 1)))
    # /spectate: its own eyes again, B's once more by the command; not its own as another's, not as B, who is no spectator.
    run("spectate")
    run("spectate")
    run(f"spectate {name_b}")
    run(f"spectate {name_a}")
    run(f"spectate @s {name_b}")
    run("spectate Nobody")
    run(f"spectate {name_b} Nobody")
    run("gamemode creative")                          # its own eyes again; on the ground: it flies no more
    step("A, creative, clicks B: nothing", lambda: a.c.send("spectator_action", mc.varint(b.entity_id + 1)))
    step("A moves back: B is shown it again", lambda: a.move(dx=-0.25))
    run(f"gamemode adventure {name_b}")
    run(f"gamemode adventure {name_b}")
    run("data get entity @p[gamemode=adventure] playerGameType")
    run("data get entity @p[gamemode=!creative] previousPlayerGameType")
    run("gamemode survival @a")
    run("gamemode sideways")
    run("gamemode")
    run("gamemode creative Nobody")
    run("gamemode creative", b)                       # not an operator's
    step("A switches to adventure", lambda: a.c.send("change_game_mode", mc.varint(2)))
    step("B switches to creative, and may not", lambda: b.c.send("change_game_mode", mc.varint(1)))
    run("defaultgamemode creative")
    run("defaultgamemode nonsense")
    run("gamemode creative @a")

    # ---- attributes: /attribute, and what a tag's `attributes` make of an entity
    section("attribute")
    luck = "attribute @s minecraft:luck"
    left = []       # the modifiers the script leaves on A's luck
    for op in attribute_sums():
        if op[0] == "base":
            run(f"{luck} base set {op[1]}", ticks=1)
        elif op[0] == "add":
            run(f"{luck} modifier add {op[1]} {op[2]} {op[3]}", ticks=1)
            left.append(op[1])
        elif op[0] == "remove":
            run(f"{luck} modifier remove {op[1]}", ticks=1)
            left.remove(op[1])
        else:
            run(f"{luck} get", ticks=1)
    # What the server offers for a modifier's id - asked by a line, it makes the instance too.
    # (One line a step: of several a tick the server answers the last.)
    for line in (f"/{luck} modifier remove ", f"/{luck} modifier remove probe:a", f"/{luck} modifier value get a",
                 f"/{luck} modifier value get PROBE:M", "/attribute @s minecraft:armor modifier remove ",
                 "/attribute @s minecraft:block_interaction_range modifier remove ", "/attribute @s ", "/attribute @s minecraft:gr",
                 "/attribute @s minecraft:luck modifier add ", "/attribute Nobody minecraft:luck modifier remove ",
                 "/attribute @s minecraft:follow_range modifier remove ", "/attribute @s minecraft:nonsense modifier remove "):
        step(f"suggestions: {line!r}", lambda line=line: a.suggest(line))
    run("data get entity @s attributes")              # armor, too: a line that was asked about made it
    for name in left:
        run(f"{luck} modifier remove {name}", ticks=1)
    run(f"{luck} base reset")
    run(f"{luck} base reset")                         # as it is: said all the same
    run(f"{luck} base get")
    run(f"{luck} get 10")
    # every way to write it, on what a player has by itself
    gravity = "attribute @s minecraft:gravity"
    run(f"{gravity} get")
    run(f"{gravity} get 1000")
    run(f"{gravity} get -2.5")
    run(f"{gravity} base get")
    run(f"{gravity} base get 100")
    run("attribute @s gravity base set 0.05")         # the namespace is minecraft's by itself
    run(f"{gravity} get")
    run(f"{gravity} base set 5")                      # more than it may be: the base is 5, the value what it may be
    run(f"{gravity} get")
    run(f"{gravity} base get")
    run(f"{gravity} base set -7.25")
    run(f"{gravity} get")
    run(f"{gravity} base reset")
    run(f"{gravity} get")
    run("attribute @s minecraft:armor modifier add probe:plate 3 add_value")
    run("attribute @s minecraft:armor modifier add probe:plate 5 add_multiplied_base")    # of that id there is one
    run("attribute @s minecraft:armor modifier add plate 0.5 add_multiplied_total")       # minecraft:plate
    run("attribute @s minecraft:armor get")
    run("attribute @s minecraft:armor modifier value get probe:plate")
    run("attribute @s minecraft:armor modifier value get probe:plate 10")
    run("attribute @s minecraft:armor modifier value get probe:none")
    run("attribute @s minecraft:armor modifier remove probe:plate")
    run("attribute @s minecraft:armor modifier remove probe:plate")                      # none of that id
    run("attribute @s minecraft:armor modifier remove minecraft:plate")
    run("attribute @s minecraft:armor get")
    # what a player's own tick keeps on it (ServerPlayer.updatePlayerAttributes), and what it is as it joins
    run("attribute @s minecraft:movement_speed get")
    run("attribute @s minecraft:movement_speed base get")
    run("attribute @s minecraft:block_interaction_range get")
    run("attribute @s minecraft:block_interaction_range modifier value get minecraft:creative_mode_block_range")
    run("attribute @s minecraft:entity_interaction_range get")
    run("attribute @s minecraft:waypoint_transmit_range get")
    run("gamemode survival")
    run("attribute @s minecraft:block_interaction_range get")
    run("attribute @s minecraft:entity_interaction_range get")
    run("attribute @s minecraft:block_interaction_range modifier value get minecraft:creative_mode_block_range")
    run("gamemode creative")
    run("attribute @s minecraft:block_interaction_range get")
    run(f"attribute {name_b} minecraft:jump_strength get")
    run(f"attribute {name_b} minecraft:jump_strength base set 0.5")
    run(f"attribute {name_b} minecraft:jump_strength base reset")
    run("data get entity @s attributes")
    # What the enchantments of a stack give whoever holds or wears it (EnchantmentHelper.forEachModifier,
    # by LivingEntity.collectEquipmentChanges): a modifier for the slot the stack is in, if the
    # enchantment is for that slot - there with the stack, gone with it, and never saved. (Sticks all:
    # what a tool or a piece of armour gives by itself is its ATTRIBUTE_MODIFIERS, which our server
    # does not read yet - docs/architecture.md, "Attributes".)
    enchantments = {n: i for i, n in enumerate(mc.load_registry("enchantment"))}

    def ench(**levels) -> dict:
        ids = sorted((enchantments["minecraft:" + n], lvl) for n, lvl in levels.items())
        return {"kEnchantments": mc.varint(len(ids)) + b"".join(mc.varint(i) + mc.varint(lvl) for i, lvl in ids)}

    HEAD, FEET, OFFHAND = 5, 8, 45      # slots of the inventory's own menu
    fast = "attribute @s minecraft:mining_efficiency"
    run(f"{fast} get")
    step("A takes a stick with efficiency V in hand", lambda: (a.give(36, "kStick", 1, ench(efficiency=5)), a.select(0)))
    run(f"{fast} get")
    run(f"{fast} modifier value get minecraft:enchantment.efficiency/mainhand")
    run(f"{fast} base get")
    step("...and another slot", lambda: a.select(1))
    run(f"{fast} get")
    run(f"{fast} modifier value get minecraft:enchantment.efficiency/mainhand")
    step("the stick again, and one with efficiency II in the other hand: which is no hand it is for",
         lambda: (a.select(0), a.give(OFFHAND, "kStick", 1, ench(efficiency=2))))
    run(f"{fast} get")
    run(f"{fast} modifier value get minecraft:enchantment.efficiency/offhand")
    step("efficiency III in place of V", lambda: a.give(36, "kStick", 1, ench(efficiency=3)))
    run(f"{fast} get")
    step("on its head, aqua affinity and respiration II", lambda: a.give(HEAD, "kStick", 1, ench(aqua_affinity=1, respiration=2)))
    run("attribute @s minecraft:submerged_mining_speed get")
    run("attribute @s minecraft:submerged_mining_speed modifier value get minecraft:enchantment.aqua_affinity/head")
    run("attribute @s minecraft:oxygen_bonus get")
    step("on its feet, depth strider III, fire protection II and blast protection IV",
         lambda: a.give(FEET, "kStick", 1, ench(depth_strider=3, fire_protection=2, blast_protection=4)))
    run("attribute @s minecraft:water_movement_efficiency get")
    run("attribute @s minecraft:burning_time get")
    run("attribute @s minecraft:burning_time modifier value get minecraft:enchantment.fire_protection/feet")
    run("attribute @s minecraft:explosion_knockback_resistance get")
    step("on its head, fire protection I instead", lambda: a.give(HEAD, "kStick", 1, ench(fire_protection=1)))
    run("attribute @s minecraft:burning_time get")
    run("attribute @s minecraft:submerged_mining_speed get")
    run("attribute @s minecraft:burning_time modifier add minecraft:enchantment.fire_protection/legs -0.5 add_value")   # anybody's, of such a name
    run("data get entity @s attributes")
    step("all of it off", lambda: (a.give(HEAD, None), a.give(FEET, None), a.give(OFFHAND, None), a.give(36, None)))
    run(f"{fast} get")
    run("attribute @s minecraft:burning_time get")
    run("attribute @s minecraft:burning_time modifier remove minecraft:enchantment.fire_protection/legs")
    run("data get entity @s attributes")
    # ...an armor stand too: it lives, and has the attributes every living thing has.
    stand = "@e[tag=ap,limit=1]"
    run('summon armor_stand ~ ~ ~3 {Tags:["ap"],equipment:{feet:{id:"minecraft:stick",components:{'
        '"minecraft:enchantments":{"minecraft:fire_protection":2,"minecraft:depth_strider":1}}}}}')
    run(f"attribute {stand} minecraft:burning_time get")
    run(f"attribute {stand} minecraft:water_movement_efficiency get")
    run(f"attribute {stand} minecraft:mining_efficiency get")       # it has none
    run(f"data get entity {stand} attributes")
    run("kill @e[tag=ap]")
    # what it is not
    run("attribute @s minecraft:nonsense get")
    run("attribute @s Minecraft:Gravity get")
    run("attribute @s minecraft:follow_range get")                # a player has none
    run("attribute @s minecraft:follow_range base get")
    run("attribute @s minecraft:follow_range base set 3")
    run("attribute @s minecraft:follow_range base reset")
    run("attribute @s minecraft:follow_range modifier add probe:far 1 add_value")
    run("attribute @s minecraft:follow_range modifier remove probe:far")
    run("attribute @s minecraft:follow_range modifier value get probe:far")
    run("attribute @a minecraft:gravity get")                     # one entity, no more
    run("attribute Nobody minecraft:gravity get")
    run("attribute @s minecraft:gravity")
    run("attribute @s minecraft:gravity base set")
    run("attribute @s minecraft:gravity base set fast")
    run("attribute @s minecraft:gravity modifier add probe:a 1")
    run("attribute @s minecraft:gravity modifier add probe:a 1 nonsense")
    run("attribute @s minecraft:gravity modifier add Probe:A 1 add_value")
    run("attribute @s minecraft:gravity get", b)                  # not an operator's
    run('summon item ~ ~ ~3 {Tags:["ap"],Item:{id:"minecraft:stone"},PickupDelay:32767}')
    run("attribute @e[tag=ap,limit=1] minecraft:gravity get")     # nothing that lives
    run("attribute @e[tag=ap,limit=1] minecraft:gravity base set 1")
    run("kill @e[tag=ap]")
    # a mob: what it has by itself, and its health under the most it may have - which is looked
    # at when the mob next ticks, not when the command is read
    pig = "@e[tag=ap,limit=1]"
    run('summon pig ~ ~ ~3 {Tags:["ap"],NoAI:1b}')
    run(f"attribute {pig} minecraft:max_health get")
    run(f"attribute {pig} minecraft:movement_speed get")
    run(f"attribute {pig} minecraft:follow_range get")
    run(f"attribute {pig} minecraft:attack_damage get")           # a pig has none
    run(f"data get entity {pig} attributes")
    step("a pig's health, as its most is set under it and before it ticks",
         lambda: a.c.send_together(("chat_command", mc.mc_str(f"attribute {pig} minecraft:max_health base set 4")),
                                   ("chat_command", mc.mc_str(f"data get entity {pig} Health"))))
    run(f"data get entity {pig} Health")
    run(f"attribute {pig} minecraft:max_health base set 40")
    run(f"data get entity {pig} Health")
    run(f"attribute {pig} minecraft:max_health modifier add probe:frail -0.5 add_multiplied_total")
    run(f"data get entity {pig} Health")
    run(f"attribute {pig} minecraft:max_health modifier add probe:frailer -100 add_value")   # under the least there is
    run(f"attribute {pig} minecraft:max_health get")
    run(f"data get entity {pig} Health")
    run(f"data get entity {pig} attributes")
    run("kill @e[tag=ap]")
    run("summon pig ~ ~ ~3")                                       # without a tag: Mob.finalizeSpawn, and its bonus
    run("attribute @e[type=pig,distance=..6,limit=1] minecraft:follow_range modifier value get minecraft:random_spawn_bonus 0")
    run("attribute @e[type=pig,distance=..6,limit=1] minecraft:follow_range modifier remove minecraft:random_spawn_bonus")
    run("attribute @e[type=pig,distance=..6,limit=1] minecraft:follow_range get")
    run("kill @e[type=pig,distance=..6]")
    # a tag's `attributes` (AttributeInstance.Packed.LIST_CODEC), right and wrong
    for tag in ('[{id:"minecraft:gravity",base:0.02d}]',
                '[{id:"gravity",base:0.03d}]',
                '[{id:"minecraft:gravity"}]',                                             # no base
                '[{id:"minecraft:gravity",base:1}]',                                      # a number of another kind
                '[{id:"minecraft:gravity",base:0.5f}]',
                '[{id:"minecraft:gravity",base:"heavy"}]',
                '[{id:"minecraft:nonsense",base:1d},{id:"minecraft:gravity",base:0.02d}]',
                '[{id:"Minecraft:Gravity",base:1d},{id:"minecraft:gravity",base:0.02d}]',
                '[{id:"minecraft:attack_damage",base:5d},{id:"minecraft:gravity",base:0.02d}]',   # a pig has no such
                '[{base:0.5d},{id:"minecraft:gravity",base:0.02d}]',
                '[{id:"minecraft:gravity",base:0.02d},{id:"minecraft:gravity",base:0.04d}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",amount:0.01d,operation:"add_value"}]}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",amount:0.01d,operation:"nonsense"}]}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",operation:"add_value"}]}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{amount:0.01d,operation:"add_value"}]}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",amount:0.01d,operation:"add_value"},'
                '{id:"probe:b",amount:1,operation:"add_multiplied_base"},{id:"b",amount:0.5f,operation:"add_multiplied_total"}]}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:{}}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",amount:0.01d,operation:"add_value"},'    # a wrong one among right ones
                '{id:"probe:b",amount:1d,operation:"nonsense"},{id:"probe:c",amount:0.03d,operation:"add_value"}]}]',
                '[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",amount:"much",operation:"add_value"}]}]',
                '[{id:5,base:0.5d},{id:"minecraft:gravity",base:0.02d},7,{id:"minecraft:armor",base:2d}]',
                '{}', '5', '[]', '[5]'):
        run(f'summon pig ~ ~ ~3 {{Tags:["ap"],NoAI:1b,attributes:{tag}}}')
        run(f"attribute {pig} minecraft:gravity get")
        run(f"data get entity {pig} attributes")
        run("kill @e[tag=ap]")
    # One id under two operations, and one attribute named twice: what loading leaves in the maps.
    run('summon pig ~ ~ ~3 {Tags:["ap"],NoAI:1b,attributes:[{id:"minecraft:armor",base:1d,modifiers:['
        '{id:"probe:x",amount:0.25d,operation:"add_value"},{id:"probe:x",amount:0.5d,operation:"add_multiplied_base"}]}]}')
    run(f"attribute {pig} minecraft:armor get")
    run(f"attribute {pig} minecraft:armor modifier value get probe:x")
    run(f"data get entity {pig} attributes")
    run(f"attribute {pig} minecraft:armor modifier remove probe:x")
    run(f"attribute {pig} minecraft:armor get")
    run(f"attribute {pig} minecraft:armor modifier remove probe:x")
    run(f"data get entity {pig} attributes")
    run("kill @e[tag=ap]")
    run('summon pig ~ ~ ~3 {Tags:["ap"],NoAI:1b,attributes:[{id:"minecraft:armor",base:1d,modifiers:['
        '{id:"probe:x",amount:2d,operation:"add_value"}]},{id:"minecraft:armor",base:3d,modifiers:['
        '{id:"probe:y",amount:0.5d,operation:"add_multiplied_total"}]}]}')
    run(f"attribute {pig} minecraft:armor get")
    run(f"data get entity {pig} attributes")
    run("kill @e[tag=ap]")
    # What a stack gives whoever holds or wears it (ItemStack.forEachModifier: the item's ATTRIBUTE_MODIFIERS, in the
    # slot they are for, with its wearer's next tick - and gone with the stack; nothing of them is saved).
    run('summon pig ~ ~ ~3 {Tags:["ap"],NoAI:1b,equipment:{chest:{id:"minecraft:iron_chestplate"},'
        'feet:{id:"minecraft:netherite_boots"},mainhand:{id:"minecraft:diamond_sword"},offhand:{id:"minecraft:diamond_helmet"}}}', ticks=3)
    for attribute in ("armor", "armor_toughness", "knockback_resistance", "attack_speed"):
        run(f"attribute {pig} minecraft:{attribute} get")
    run(f"attribute {pig} minecraft:armor modifier value get minecraft:armor.chestplate")
    run(f"attribute {pig} minecraft:armor modifier value get minecraft:armor.helmet")      # held, not worn: none
    run(f"data get entity {pig} attributes")
    run("kill @e[tag=ap]")
    # Health, beside the most it may be (which a tag reads first)
    for tag in ('attributes:[{id:"minecraft:max_health",base:40d}]', 'attributes:[{id:"minecraft:max_health",base:40d}],Health:30f',
                'attributes:[{id:"minecraft:max_health",base:40d}],Health:50f', 'attributes:[{id:"minecraft:max_health",base:4d}]',
                'attributes:[{id:"minecraft:max_health",base:4d}],Health:9f'):
        run(f'summon pig ~ ~ ~3 {{Tags:["ap"],NoAI:1b,{tag}}}')
        run(f"data get entity {pig} Health")
        run("kill @e[tag=ap]")

    # ---- health and damage: /damage, /kill, what dies
    def hurting(on: bool) -> None:
        # The test world is peaceful, where a player is hurt by nothing that scales with the
        # difficulty and heals by itself (compare.py starts ours as vanilla's is). For both sections,
        # or the one that is played: what is hurt in the first is to be as hurt in the second.
        if not only or any(word in name for name in ("damage", "death", "sleep", "effect") for word in only):
            type_on_console("difficulty normal" if on else "difficulty peaceful")
            type_on_console(f"gamerule minecraft:natural_health_regeneration {'false' if on else 'true'}")

    def together(*commands: str) -> None:
        """Lines the server reads in one loop: a player's ticks are its server's loops, which a step does not count."""
        step(" + ".join("/" + c for c in commands),
             lambda: a.c.send_together(*(("chat_command", mc.mc_str(c)) for c in commands)), ticks=20)

    home = {a: f"{ox}.5 {oy} {oz}.5 0 0", b: f"{ox + 2}.5 {oy} {oz}.5 0 0"}
    hog = "@e[tag=dp,limit=1]"
    section("damage")
    hurting(True)
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run('summon pig ~ ~ ~3 {Tags:["dp"],NoAI:1b}')
    run(f"damage {hog} 3", ticks=2)
    run(f"data get entity {hog} HurtTime")
    run(f"data get entity {hog} Health", ticks=20)
    # Within ten ticks of a hit only what a harder one adds is taken, and one no harder is none.
    run(f"damage {hog} 1", ticks=1)
    run(f"damage {hog} 2.5", ticks=1)
    run(f"damage {hog} 2", ticks=1)
    run(f"data get entity {hog} Health", ticks=20)
    for kind in ("minecraft:fall", "minecraft:drown", "minecraft:on_fire", "minecraft:cactus"):
        run(f"damage {hog} 0.5 {kind}", ticks=20)
    run(f"damage {hog} 0.5 minecraft:explosion at ~ ~ ~", ticks=20)
    run(f"damage {hog} 0", ticks=20)                 # a hit of nothing is a hit
    run(f"data get entity {hog} Health")
    run("damage @e 1")                                # one entity, no more
    run(f"damage {hog} -1")
    run(f"damage {hog} 1 minecraft:nonsense")
    run("damage Nobody 1")
    run(f"damage {hog}")
    run(f"damage {hog} 1 minecraft:arrow by")
    run(f"damage {hog} 1", b)                         # not an operator's
    # What is invulnerable, and what gets by that
    run('summon pig ~ ~ ~4 {Tags:["di"],NoAI:1b,Invulnerable:1b}')
    run("damage @e[tag=di,limit=1] 1")
    run("damage @e[tag=di,limit=1] 1 minecraft:out_of_world", ticks=20)
    run("data get entity @e[tag=di,limit=1] Health")
    run("kill @e[tag=di]", ticks=5)                   # it dies: for twenty ticks it is there, dying - and nobody's to find
    run("data get entity @e[tag=di,limit=1] DeathTime")
    run("kill @e[tag=di]", ticks=20)
    run(f"damage {hog} 100", ticks=25)                # ...and so does what a hit kills
    # What is not alive: an item has five points of health, an armor stand is not hurt by nobody
    run('summon item ~ ~ ~5 {Tags:["dq"],PickupDelay:32767,Item:{id:"minecraft:stone",count:1}}')
    run("damage @e[tag=dq,limit=1] 2")
    run("data get entity @e[tag=dq,limit=1] Health")
    run("damage @e[tag=dq,limit=1] 4")
    run("data get entity @e[tag=dq,limit=1] Health")
    run('summon armor_stand ~ ~ ~5 {Tags:["dq"]}')
    run("damage @e[tag=dq,limit=1] 1")
    run("kill @e[tag=dq]")
    # A player: one who is creative is hurt by what gets by that
    run("damage @s 2")
    run("damage @s 2 minecraft:out_of_world", ticks=20)
    run("data get entity @s Health")
    run(f"gamemode survival {name_b}")
    # What its own body does to it: a fall is its packets' - one a loop, as a client sends them -
    # with nothing for the first three blocks, and "on the ground" in a packet that names no place.
    def b_at(what: str, y: float, on_ground: bool, ticks: int = 2) -> None:
        step(what, lambda: b.c.send("move_player_pos", struct.pack(">dddB", ox + 2.5, y, oz + 0.5, 1 if on_ground else 0)),
             ticks=ticks)
    b_at("B is four blocks up", oy + 4, False)
    b_at("...and down", oy, True, ticks=20)
    b_at("B is five blocks up", oy + 5, False)
    b_at("...down, and not yet on the ground", oy, False)
    step("...and on it", lambda: b.c.send("move_player_status_only", b"\x01"), ticks=20)
    b_at("B is three blocks up", oy + 3, False)
    b_at("...and down: nothing", oy, True, ticks=20)
    run(f"data get entity {name_b} Health")
    run(f"damage {name_b} 4", ticks=20)
    run(f"data get entity {name_b} Health")
    together(f"damage {name_b} 1", f"damage {name_b} 2.5", f"damage {name_b} 2")
    for kind in ("minecraft:on_fire", "minecraft:drown", "minecraft:sweet_berry_bush", "minecraft:freeze", "minecraft:fall"):
        run(f"damage {name_b} 1 {kind}", ticks=20)
    run(f"damage {name_b} 1 minecraft:explosion at ~ ~ ~", ticks=20)
    run(f"damage {name_b} 1 minecraft:mob_attack by @s", ticks=20)         # a blow from somebody: it is thrown back
    run(f"damage {name_b} 0.5 minecraft:arrow by {hog} from @s", ticks=20)
    run(f"data get entity {name_b} Health")
    # What each difficulty makes of a hit on a player (Player.hurtServer): of a blast always, of any other when what lives
    # and is no player is behind it, whatever hit - and in a peaceful world it is no hit. (At the most 17.75 points of B's
    # twenty: on hard.) A pig takes what the hit is. What comes after this is on normal again. (B's fight is over three
    # hundred of its loops after the last hit - CombatTracker.recheckStatus - and its death below is to come before that:
    # the blows are the end of each round.)
    run('summon pig ~ ~ ~3 {Tags:["dh","dm"],NoAI:1b}')
    run('summon armor_stand ~ ~ ~4 {Tags:["dh","ds"]}')
    sow, stand = "@e[tag=dm,limit=1]", "@e[tag=ds,limit=1]"
    for difficulty in ("easy", "hard", "peaceful"):
        run(f"difficulty {difficulty}")
        for line, ticks in ((f"effect give {name_b} minecraft:instant_health 1 4 true", 5),
                            (f"damage {sow} 2.5 minecraft:mob_attack by {stand}", 5),
                            (f"data get entity {sow} Health", 5),
                            (f"damage {name_b} 1 minecraft:mob_attack by {sow}", 20),
                            (f"damage {name_b} 2.5 minecraft:mob_attack by {sow}", 20),
                            (f"damage {name_b} 2.5 minecraft:arrow by @s from {stand}", 20),
                            (f"damage {name_b} 2.5 minecraft:arrow by {sow} from @s", 20),
                            (f"damage {name_b} 2.5 minecraft:player_explosion by @s", 20),
                            (f"damage {name_b} 2.5 minecraft:fall", 20),
                            (f"data get entity {name_b} Health", 5)):
            step(f"on {difficulty}: /{line}", lambda line=line: a.say(line), ticks=ticks)
    run("difficulty normal")
    run("kill @e[tag=dh]", ticks=25)
    run(f"tp {name_b} {home[b]}")
    run("gamemode creative @a")
    run("kill @e[type=item,distance=..8]")

    # ---- a player dies, and comes back
    section("death")
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run(f"gamemode survival {name_b}")
    # (Whose hit a death is put down to is remembered for a hundred ticks - of a player, which are
    # its server's loops: more of them than that, before anybody dies.)
    step("a while passes", None, ticks=5, loops=120)

    def gone(log: list) -> bool:    # whoever died is shown no more: the twenty ticks of its death are over
        return any(x[0] == "entity_event" and bytes.fromhex(x[1])[4] == 60 for x in log)

    def back(bot, near: bool = False) -> None:
        """The death screen's button, and back to where it stood (a server puts who comes back at the
        world's spawn) - told, as a client tells, when its new level is there: until then nothing hurts it.
        `near`: it comes back in sight of the other bot, and is shown it in this step - when its chunks are there."""
        mark = len(bot.log)

        def sees(log: list) -> bool:
            if any(x[0] == "add_entity" for x in bot.log[mark:]):
                return True
            # (Its chunks there, and its client's word that it has them and where it is: see `arrived` below.)
            if bot.watch.centre is not None and not mc.view_chunks(*bot.watch.centre, VIEW) - bot.watch.chunks:
                bot.c.send_together(("player_loaded", b""), ("move_player_status_only", b"\x01"))
            return False
        step(f"{'A' if bot is a else 'B'} asks to come back", lambda: bot.c.send("client_command", mc.varint(0)),
             until=sees if near and wanted() else None)
        if wanted():
            lock.chunks(bot)
        run(f"data get entity {bot.name} Health")
        # ...its chunks there, and who stands in them shown (a loop or two after the chunk): all in this step.
        shown = [0]

        def arrived(log: list) -> bool:
            if bot.watch.centre is None or mc.view_chunks(*bot.watch.centre, VIEW) - bot.watch.chunks:
                return False
            if shown[0] == 0:   # (a client says where it is every tick: ours looks at who sees whom when one does -
                # and vanilla takes no word of where it is from a client that has not said its level is there)
                bot.c.send_together(("player_loaded", b""), ("move_player_status_only", b"\x01"))
            shown[0] += 1
            return shown[0] > 4
        step(f"/tp {bot.name} {home[bot]}", lambda: a.say(f"tp {bot.name} {home[bot]}"), until=arrived)
        step("...and is there", None)

    def dies(*commands: str, bot=b, near: bool = False) -> None:
        if len(commands) == 1:
            step("/" + commands[0], lambda: a.say(commands[0]), until=gone)
        else:
            step(" + ".join("/" + c for c in commands),
                 lambda: a.c.send_together(*(("chat_command", mc.mc_str(c)) for c in commands)), until=gone)
        back(bot, near)

    run(f"give {name_b} stone 3")
    step(f"/kill {name_b}", lambda: a.say(f"kill {name_b}"), until=gone)      # what it carried lies there
    run("kill @e[type=item,distance=..8]")
    run(f"data get entity {name_b} Health")
    run(f"damage {name_b} 1")                         # nothing hurts the dead
    run(f"kill {name_b}")                             # ...and nothing kills them, though it says so
    back(b)
    dies(f"damage {name_b} 100 minecraft:fall")
    dies(f"damage {name_b} 100 minecraft:player_attack by @s")
    dies(f"damage {name_b} 1 minecraft:player_attack by @s", f"damage {name_b} 100 minecraft:lava")   # ...whom the next death is put down to
    dies(f"damage {name_b} 100 minecraft:bad_respawn_point")
    dies(f"damage {name_b} 100 minecraft:out_of_world")
    # ...and of a fall of its own, from a high place
    b_at("B is thirty blocks up", oy + 30, False)
    step("...and down", lambda: b.c.send("move_player_pos", struct.pack(">dddB", ox + 2.5, oy, oz + 0.5, 1)), until=gone)
    back(b)
    run('summon pig ~ ~ ~3 {Tags:["dp"],NoAI:1b,CustomName:"Hamlet"}')
    dies(f"damage {name_b} 100 minecraft:mob_attack by {hog}")
    dies(f"damage {name_b} 1 minecraft:mob_attack by {hog}", f"damage {name_b} 100 minecraft:lava")          # ...put down to the pig
    dies(f"damage {name_b} 100 minecraft:arrow by {hog} from @s")
    run("kill @e[tag=dp]", ticks=25)
    dies("kill @s", bot=a)                            # the creative die of this too
    run("kill @e[type=item,distance=..8]")
    run("gamemode creative @a")
    hurting(False)

    # ---- beds: who may lie down and when, what the others are shown, who rises why, where one comes
    # back to, and the night that passes. (A player's ticks are its server's loops: a step that waits
    # for a sleeper to sleep deeply waits for what that brings.)
    section("sleep")
    hurting(True)       # (a peaceful world has no monster to keep anybody awake, and heals who was woken by a hit)
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run(f"gamemode survival {name_b}")
    # (The time as a number: what day it is by now is each server's own - a sprint is as long as it is.)
    run("time set 6000")
    run(f"setblock {ox + 2} {oy} {oz + 2} red_bed[facing=south]")
    run(f"setblock {ox + 2} {oy} {oz + 3} red_bed[facing=south,part=head]")
    bed_seq = [3000]

    def click(bot, dx: int, dy: int, dz: int) -> None:
        bed_seq[0] += 1
        bot.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(ox + dx, oy + dy, oz + dz) + mc.varint(1) +
                   struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(bed_seq[0]))

    def b_gets(name: str):
        """until=: B was sent such a packet since this was asked for."""
        mark = len(b.log)
        return lambda log: any(x[0] == name for x in b.log[mark:])

    def lies_down(what: str, dz: int = 2) -> None:
        step(what, lambda: click(b, 2, 0, dz), until=b_gets("player_position"))

    step("B clicks the foot of a bed by day", lambda: click(b, 2, 0, 2))
    step("B clicks its head: the place it comes back to is that already", lambda: click(b, 2, 0, 3))
    run(f"data get entity {name_b} respawn")
    run("time set 18000")
    run('summon silverfish ~7 ~ ~3 {NoAI:1b,Silent:1b,Tags:["sl"]}')     # (a monster that leaves nothing when it dies)
    step("B clicks the bed with a monster near", lambda: click(b, 2, 0, 2))
    run("kill @e[tag=sl]", ticks=25)
    run(f"tp {name_b} {ox + 2}.5 {oy} {oz - 2}.5 0 0")
    step("B clicks the bed from five blocks off", lambda: click(b, 2, 0, 2))
    run(f"tp {name_b} {home[b]}")
    run(f"setblock {ox + 2} {oy + 1} {oz + 3} stone")
    step("B clicks the bed with a stone over its head", lambda: click(b, 2, 0, 2))
    run(f"setblock {ox + 2} {oy + 1} {oz + 3} air")
    lies_down("B lies down")
    step("A clicks the bed B lies in", lambda: click(a, 2, 0, 2))
    step("B moves in its sleep: three blocks, which it is taken back from",
         lambda: b.c.send("move_player_pos", struct.pack(">dddB", ox + 2.5, oy, oz + 0.5, 1)))
    step("B leaves the bed", lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(0) + mc.varint(0)),
         until=b_gets("animate"))
    lies_down("B lies down by the head", dz=3)
    step(f"/damage {name_b} 1", lambda: a.say(f"damage {name_b} 1"), ticks=20, until=b_gets("animate"))
    lies_down("B lies down, hurt")
    step(f"/tp {name_b} {home[b]}", lambda: a.say(f"tp {name_b} {home[b]}"), until=b_gets("animate"))
    lies_down("B lies down once more")
    # The bed goes from under it. (It is left in the air where it lay, and a server would not have that for long.)
    step(f"/setblock {ox + 2} {oy} {oz + 2} air", lambda: a.say(f"setblock {ox + 2} {oy} {oz + 2} air"), until=b_gets("animate"))
    run(f"tp {name_b} {home[b]}")
    run("kill @e[type=item,distance=..8]")
    # A bed of straw: slept in, never where one comes back to, and gone when its sleeper rises.
    run(f"setblock {ox + 2} {oy} {oz + 2} straw_bed[facing=south]")
    run(f"setblock {ox + 2} {oy} {oz + 3} straw_bed[facing=south,part=head]")
    lies_down("B lies down on straw")
    step("B leaves the straw", lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(0) + mc.varint(0)),
         until=b_gets("animate"))
    run(f"data get entity {name_b} respawn")
    # The night passes when as many sleep as the rule asks - each for a hundred ticks of its own.
    run("gamerule minecraft:players_sleeping_percentage")
    run("gamerule minecraft:players_sleeping_percentage 101")
    run(f"setblock {ox + 2} {oy} {oz + 2} red_bed[facing=south]")
    run(f"setblock {ox + 2} {oy} {oz + 3} red_bed[facing=south,part=head]")
    lies_down("B lies down under a rule of more than everyone")
    run("gamerule minecraft:players_sleeping_percentage 50")
    run("gamerule minecraft:players_sleeping_percentage 50")
    run("gamerule minecraft:players_sleeping_percentage -1")
    step("...and half are enough: the night passes", None, until=b_gets("animate") if wanted() else None)
    run("time query time")
    step("B clicks the bed in the morning", lambda: click(b, 2, 0, 2))
    run("gamerule minecraft:players_sleeping_percentage 100")
    # Where one comes back to: beside the bed; nowhere of its own once the bed is gone; where a command said.
    run(f"tp {name_b} {ox + 6}.5 {oy} {oz}.5 0 0")
    dies(f"kill {name_b}", near=True)
    run(f"setblock {ox + 2} {oy} {oz + 2} air")
    run("kill @e[type=item,distance=..8]")
    dies(f"kill {name_b}")
    run(f"data get entity {name_b} respawn")
    run(f"spawnpoint {name_b} {ox + 4} {oy} {oz + 4} 90 10")
    run(f"spawnpoint {name_b} {ox + 4} {oy} {oz + 4}")
    run("spawnpoint", b)                              # not an operator's
    run("spawnpoint")
    run("spawnpoint @a")
    run(f"spawnpoint {name_b} ~4 ~ ~4 45 -100")
    run(f"data get entity {name_b} respawn")
    dies(f"kill {name_b}", near=True)
    run(f"setblock {ox + 4} {oy + 1} {oz + 4} stone")
    dies(f"kill {name_b}")                            # a place a command said, with no room: none any more
    run(f"setblock {ox + 4} {oy + 1} {oz + 4} air")
    run("kill @e[type=item,distance=..8]")
    run("gamemode creative @a")
    run("time set 6000")
    hurting(False)

    # ---- the weather: /weather, and what everyone is told of the sky tick by tick - a hundredth of
    # rain or of thunder a tick, "it rains" when that is more than a fifth - and someone who comes
    # into the rain. Durations are said, or the ticks watched are fewer than the least one drawn.
    # (A server that has run for long may be in the rain: cleared first, and not recorded.)
    section("weather")
    if wanted():
        type_on_console("gamerule minecraft:advance_weather true")
        type_on_console("weather clear 1d")
        lock.step(105)
    run("weather")
    run("weather snow")
    run("weather rain 0")
    run("weather rain 1x")
    run("weather rain 1d", ticks=25)                  # with the twentieth tick it rains
    run("weather rain", b)                            # not B's
    if wanted():
        mark_a, mark_b = len(a.log), len(b.log)
        w = Prober(port, (name_a + "W")[:16])
        w.begin(lock)
        lock.step(3)
        lock.leave(w)
        w.c.close()
        lock.step(2)
        steps.append({"step": "W comes into the rain and leaves", "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:], "C": w.log})
    run("weather thunder 1d", ticks=110)              # the rain to the full, the thunder behind it
    run("weather rain 30s", ticks=105)                # the thunder goes
    run("weather clear 3", ticks=30)                  # a clear spell that is over at once: what comes behind it
    run("weather clear 1d", ticks=110)
    run("weather rain 1", ticks=30)                   # a rain of one tick - and the thunder's timer with it
    run("weather clear 1d", ticks=40)
    run("weather thunder 5", ticks=30)
    run("weather clear 1d", ticks=40)
    run("weather rain", ticks=5)                      # for as long as is drawn
    run("weather thunder", ticks=5)
    run("weather clear", ticks=110)
    run("gamerule minecraft:advance_weather")
    run("gamerule minecraft:advance_weather false")
    run("gamerule minecraft:advance_weather false")
    run("weather rain 1", ticks=30)                   # the weather stands as it was set
    run("gamerule minecraft:advance_weather true", ticks=10)
    run("weather clear 1d", ticks=40)

    # ---- the world's spawn: where it is said to be and how one faces there, who is told, where the dead come back.
    # (A server puts the dead and the newcomers somewhere ten blocks around it: the rule respawn_radius is 0 on both for all of a
    # comparison, compare.py says so - and the spawn each world had is given back at the end.)
    section("spawn")
    if wanted():
        was = next(spawn for name, spawn in reversed(a.log) if name == "set_default_spawn_position")
        r_was = mc.Reader(bytes.fromhex(was))
        world_spawn = (r_was.str(), mc.unpack_block_pos(r_was.u64()), r_was.f32(), r_was.f32())
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run("tp @s ~ ~ ~ 30 15")
    run(f"setworldspawn {ox + 6} {oy} {oz + 2} 450 -100")
    run(f"setworldspawn {ox + 6} {oy} {oz + 2} 90 -90")   # the same: nobody is told
    run("setworldspawn")                              # the block A is in, turned to no side
    run("setworldspawn ~6 ~ ~2 ~15 ~-5")              # ...or as far as "~" turns from where A looks
    run("setworldspawn 0 0 30000000")
    run("setworldspawn ~ ~")
    run("setworldspawn ~ ~ ~ 0")
    run("setworldspawn ~ ~ ~ 0 0 more")
    run("setworldspawn", b)                           # not an operator's
    dies(f"kill {name_b}", near=True)                 # B comes back where the world begins, turned as it says
    run(f"setworldspawn {ox + 6} {oy} {oz + 2} -135.5 30")
    dies(f"kill {name_b}", near=True)
    # ...and where there is no room for one on the ground of that column (PlayerSpawnFinder.noCollisionNoLiquid)
    run(f'summon oak_boat {ox + 6.5} {oy} {oz + 2.5} {{Tags:["dp"]}}')
    dies(f"kill {name_b}", near=True)
    run("kill @e[tag=dp]")
    for block in ("stone_slab", "water", "oak_leaves", "scaffolding", "powder_snow"):
        run(f"setblock {ox + 6} {oy} {oz + 2} {block}")
        dies(f"kill {name_b}", near=True)
        run(f"setblock {ox + 6} {oy} {oz + 2} air")
    run(f"fill {ox - 2} {oy} {oz - 6} {ox + 14} {oy} {oz + 10} air replace water")
    run(f"setblock {ox + 6} {oy + 4} {oz + 2} stone")
    dies(f"kill {name_b}", near=True)
    run("defaultgamemode adventure")
    dies(f"kill {name_b}", near=True)
    run("defaultgamemode creative")
    run(f"setblock {ox + 6} {oy + 4} {oz + 2} air")
    if wanted():
        dimension, (x, y, z), yaw, pitch = world_spawn
        type_on_console(f"setworldspawn {x} {y} {z} {yaw!r} {pitch!r}")

    # ---- the difficulty, and the one game rule there is
    section("difficulty")
    run("difficulty")
    run("difficulty", b)                              # not an operator's
    run("difficulty peaceful")                        # it is that already
    run("difficulty hard")                            # everyone is told
    run("difficulty")
    run("difficulty nonsense")
    run("difficulty easy")
    run("difficulty normal")
    run("gamerule minecraft:natural_health_regeneration")
    run("gamerule minecraft:natural_health_regeneration false")
    run("gamerule minecraft:natural_health_regeneration false")
    run("gamerule minecraft:natural_health_regeneration")
    run("gamerule minecraft:natural_health_regeneration true")
    run("gamerule minecraft:natural_health_regeneration", b)
    run("difficulty peaceful")

    # ---- hunger: what a way costs, what the full heal of, what the empty starve of
    section("food")
    def hunger() -> None:
        for key in ("foodLevel", "foodSaturationLevel", "foodExhaustionLevel"):
            run(f"data get entity {name_b} {key}")

    def b_moves(what: str, places: list, upto=None) -> None:
        """B's packets, each a tick of its own (two places in one tick of a client's are a kick: `_pongs`
        ends it): (x offset, y offset, on the ground) from where it stands at home. `upto`: the
        places again and again, until that holds after a round of them - looked at when what the
        round brought has had two loops to come."""
        def go():
            for lap in range(400 if upto else 1):
                for dx, dy, on_ground in places:
                    b.c.send("move_player_pos", struct.pack(">dddB", ox + 2.5 + dx, oy + dy, oz + 0.5, 1 if on_ground else 0))
                    lock._pongs()
                    lock.mark()
                if upto:
                    lock.mark()
                    lock.mark()
                    if upto(None):
                        return
            if upto:
                raise SystemExit(f"{what}: what it moves for did not come")
        step(what, go, ticks=1)

    def b_is_told(what) -> "callable":
        """until=: B was sent a set_health that `what(health, food, saturation)` holds of, since now."""
        mark = len(b.log)

        def told(_log) -> bool:
            for kind, data in b.log[mark:]:
                if kind == "set_health":
                    r = mc.Reader(bytes.fromhex(data))
                    if what(r.f32(), r.varint(), r.f32()):
                        return True
            return False
        return told

    there_and_back = [(9.0, 0.0, True), (0.0, 0.0, True)]
    if wanted():
        type_on_console("difficulty normal")
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    # (A peaceful world has fed B for as long as each server took over what came before: it begins anew.)
    if wanted():
        step(f"B begins anew: /kill {name_b}", lambda: a.say(f"kill {name_b}"), until=gone)
        back(b)
    hunger()
    run(f"data get entity {name_b} foodTickTimer")
    # Whom nothing hurts, nothing tires: a creative player sprints for nothing.
    step("B sprints", lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(1) + mc.varint(0)))
    b_moves("...nine blocks and back, creative", there_and_back)
    hunger()
    run(f"gamemode survival {name_b}")
    b_moves("...and as a survivor", there_and_back)              # a tenth of a point a block: by the centimetre
    hunger()
    b_moves("...a block and a bit", [(1.26, 0.0, True), (0.0, 0.0, True)])
    hunger()
    b_moves("...a jump, sprinting", [(0.0, 1.0, False), (0.0, 0.0, True)])
    hunger()
    step("B sprints no more", lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(2) + mc.varint(0)))
    b_moves("...walks: nothing", there_and_back)
    b_moves("...jumps", [(0.0, 1.0, False), (0.0, 0.0, True)])
    # (The server lets a player's body travel by itself too, and that one is in the air for seven loops of a jump whatever its
    # client says: a second one within them is none, and costs nothing. A bot's jump is over sooner than any client's - so the
    # next one comes when that body has come down.)
    step("...a while passes", None, ticks=1, loops=40)
    b_moves("...goes up while it is in the air: no jump", [(0.0, 1.0, False), (0.0, 2.0, False), (0.0, 0.0, True)])
    hunger()
    # (What is hurt heals by its own ticks, which no step counts: not while its numbers are read.)
    rule = "gamerule minecraft:natural_health_regeneration"
    run(f"{rule} false")
    run(f"damage {name_b} 1 minecraft:lava", ticks=20)            # a hit costs what its kind says: a tenth
    run(f"damage {name_b} 2 minecraft:drown", ticks=20)           # ...or nothing
    hunger()
    # One that is full heals of its saturation, every tenth of its ticks - which costs it that -
    # and then, fed as it is, every eightieth: until it is whole.
    if wanted():
        step(f"/{rule} true", lambda: a.say(f"{rule} true"), until=b_is_told(lambda h, f, sat: h == 20.0))
    hunger()
    # Sprinting on: the saturation goes, a point for every four of exhaustion, and then the food.
    step("B sprints", lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(1) + mc.varint(0)))
    for wanted_food in (19, 17):
        if wanted():
            b_moves(f"...until it has {wanted_food} of food", there_and_back,
                    upto=b_is_told(lambda h, f, sat, most=wanted_food: f <= most))
    hunger()
    # Seventeen is too little to heal by.
    run(f"damage {name_b} 15.5", ticks=20)
    step("...a hundred loops: as hurt as it was", None, ticks=1, loops=100)
    run(f"data get entity {name_b} Health")
    run(f"data get entity {name_b} foodTickTimer")
    # With nothing left it starves: a point every eightieth tick - on normal down to one...
    if wanted():
        b_moves("...until there is none", there_and_back, upto=b_is_told(lambda h, f, sat: f == 0))
        step("...and it starves", None, ticks=1, until=b_is_told(lambda h, f, sat: h <= 1.0))
    step("...a hundred loops: no further", None, ticks=1, loops=100)
    step("B sprints no more", lambda: b.c.send("player_command", mc.varint(b.entity_id) + mc.varint(2) + mc.varint(0)))
    run(f"data get entity {name_b} Health")
    # ...on easy not below ten (it is below), on hard to the end.
    run("difficulty easy")
    step("...a hundred loops on easy", None, ticks=1, loops=100)
    step("/difficulty hard", lambda: a.say("difficulty hard"), until=gone)
    back(b)
    hunger()                                                      # who comes back is full
    run(f"data get entity {name_b} foodTickTimer")
    # A peaceful world feeds and heals by the clock.
    run("gamerule minecraft:natural_health_regeneration false")
    run(f"damage {name_b} 6")
    step("...peaceful, and nothing heals by itself: a hundred loops", lambda: a.say("difficulty peaceful"), ticks=1, loops=100)
    run(f"data get entity {name_b} Health")
    step("...peaceful, and it does", lambda: a.say("gamerule minecraft:natural_health_regeneration true"),
         until=b_is_told(lambda h, f, sat: h == 20.0))
    run(f"tp {name_b} {home[b]}")
    run("gamemode creative @a")

    # ---- mob effects: /effect, what a client is told of them, what each does
    section("effect")
    if wanted():
        hurting(True)
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run(f"gamemode survival {name_b}")
    # (B begins anew: what it has eaten and how it is hurt is what came before's.)
    if wanted():
        step(f"B begins anew: /kill {name_b}", lambda: a.say(f"kill {name_b}"), until=gone)
        back(b)

    def b_speed_is(amplifier: int) -> bool:
        """B's speed is of this strength, by the last it was told of it."""
        last = None
        for kind, data in b.log:
            if kind == "update_mob_effect":
                r = mc.Reader(bytes.fromhex(data))
                if r.varint() and r.varint() == mc.EFFECT["kSpeed"]:
                    last = r.varint()
        return last == amplifier

    def b_is_rid_of(effect: str) -> "callable":
        """until=: B was told that this effect is over, since now."""
        mark, wanted_id = len(b.log), mc.EFFECT[effect]

        def told(_log) -> bool:
            for kind, data in b.log[mark:]:
                if kind == "remove_mob_effect":
                    r = mc.Reader(bytes.fromhex(data))
                    r.varint()
                    if r.varint() == wanted_id:
                        return True
            return False
        return told

    # Every way of writing it, and what each says.
    run("effect give @s minecraft:speed")                   # thirty seconds of it
    run("effect give @s minecraft:speed 20")                # a shorter one of the same strength: nothing
    run("effect give @s minecraft:speed 60 1")              # stronger and longer: it is that one now
    run("effect give @s speed 5 0")                         # weaker and shorter: nothing
    run("effect give @s speed 120 0")                       # weaker and longer: it lies under the other - and "failed"
    run("attribute @s minecraft:movement_speed get")
    run("effect give @s speed infinite 2 true")             # no particles: no icon
    run("data get entity @s active_effects[0].amplifier")
    run("data get entity @s active_effects[0].show_icon")
    run("data get entity @s active_effects[0].hidden_effect.amplifier")
    run("data get entity @s active_effects[0].hidden_effect.hidden_effect.amplifier")
    run("effect clear @s speed")
    run("effect clear @s speed")
    run("attribute @s minecraft:movement_speed get")
    run("effect give @s minecraft:instant_health")          # an instant one: a tick, "0 seconds"
    run("effect give @s minecraft:instant_health 5 2")
    run("effect give @s minecraft:night_vision infinite")
    run("effect give @s glowing 30 0 true")
    run("effect give @s invisibility 30")
    run("effect give @s health_boost 30 4")
    run("effect give @s absorption 30 1")
    run("data get entity @s AbsorptionAmount")
    run("effect give @s bad_omen 30 2")                     # heard by everyone near
    run("effect give @s jump_boost 30 1")
    run("attribute @s minecraft:safe_fall_distance get")
    run("effect clear")
    run("effect clear")
    run("data get entity @s AbsorptionAmount")
    run("effect give @s minecraft:nonsense")
    run("effect give @s speed 0")
    run("effect give @s speed 1000001")
    run("effect give @s speed 1 256")
    run("effect give @s speed infinite -1")
    run("effect give @s speed 10 1 maybe")
    run("effect")
    run("effect give")
    run("effect give @s")
    run("effect clear Nobody")
    run("effect clear @s nonsense")
    run("effect give @s speed", b)                           # not an operator's
    # Mobs. Poison takes a point every twenty-fifth tick, down to one; wither every fortieth, to
    # the end; regeneration gives one every fiftieth - each twice as often a level.
    fox = "@e[tag=fx,limit=1]"
    run('summon pig ~ ~ ~3 {Tags:["fx"],NoAI:1b}')
    # (Its ticks are the game's: how long each of what it has lasts yet is the same on both servers.)
    run(f"effect give {fox} speed 60 1")
    run(f"effect give {fox} speed 120 0")
    run(f"effect give {fox} speed 10 3")
    run(f"data get entity {fox} active_effects")
    run(f"effect clear {fox}")
    run(f"effect give {fox} poison 5 0", ticks=30)
    run(f"data get entity {fox} Health")
    run(f"data get entity {fox} active_effects", ticks=80)
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} poison 30 4", ticks=30)          # every tick: down to one, and no further
    run(f"data get entity {fox} Health")
    run(f"effect clear {fox}")
    run(f"effect give {fox} regeneration 4 1", ticks=85)
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} wither 4 0", ticks=85)
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} instant_health 1 0", ticks=3)
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} instant_damage", ticks=25)
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} instant_health 3 0", ticks=6)    # three ticks of it
    run(f"data get entity {fox} Health")
    # What stands between a hit and its health: resistance takes a fifth a level, fire resistance all
    # of a fire, absorption the hit itself.
    run(f"effect give {fox} resistance 30 1")
    run(f"damage {fox} 5", ticks=20)
    run(f"data get entity {fox} Health")
    run(f"damage {fox} 1 minecraft:out_of_world", ticks=20)  # which nothing resists
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} resistance 30 4")
    run(f"damage {fox} 5", ticks=20)                         # all of it: nothing
    run(f"effect clear {fox} resistance")
    run(f"effect give {fox} fire_resistance 30")
    run(f"damage {fox} 2 minecraft:on_fire", ticks=20)
    run(f"damage {fox} 2 minecraft:lava", ticks=20)
    run(f"effect give {fox} absorption 30 0")
    run(f"data get entity {fox} AbsorptionAmount")
    run(f"damage {fox} 3", ticks=20)
    run(f"data get entity {fox} AbsorptionAmount")
    run(f"data get entity {fox} Health")
    run(f"damage {fox} 3", ticks=20)                         # the last of it, and the effect with it
    run(f"data get entity {fox} AbsorptionAmount")
    run(f"data get entity {fox} Health")
    run(f"data get entity {fox} active_effects")
    run(f"effect give {fox} health_boost 30 2")
    run(f"effect give {fox} instant_health 1 3", ticks=3)
    run(f"data get entity {fox} Health")
    run(f"effect clear {fox}")                               # what it had more than it may have now is gone
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} glowing 30")
    run(f"effect give {fox} invisibility 30 0 true")
    run(f"effect clear {fox}")
    run("kill @e[tag=fx]", ticks=25)
    run("kill @e[type=item,distance=..8]")
    # Which hit the cooldown lets through: a fire it is on and a poison that bites every tick take their
    # turns in the order of its tick - the fire first.
    run('summon pig ~ ~ ~3 {Tags:["fx"],NoAI:1b,Fire:200s,Health:10f}')
    run(f"effect give {fox} poison 3 4", ticks=7)
    run(f"data get entity {fox} Health", ticks=9)
    run(f"data get entity {fox} Health", ticks=11)
    run(f"data get entity {fox} Health", ticks=13)
    run(f"data get entity {fox} Health", ticks=40)
    run(f"data get entity {fox} Health")
    run(f"effect give {fox} wither 3 3", ticks=17)
    run(f"data get entity {fox} Health", ticks=30)
    run("kill @e[tag=fx]", ticks=25)
    run("kill @e[type=item,distance=..8]")
    # What is dead already: healing harms it, harm heals it, and neither poison nor regeneration is its.
    husk = "@e[tag=fh,limit=1]"
    run('summon husk ~ ~ ~3 {Tags:["fh"],NoAI:1b}')
    run(f"effect give {husk} instant_health", ticks=25)
    run(f"data get entity {husk} Health")
    run(f"effect give {husk} instant_damage", ticks=3)
    run(f"data get entity {husk} Health")
    run(f"effect give {husk} poison")
    run(f"effect give {husk} regeneration")
    run(f"effect give {husk} wither 2", ticks=45)
    run(f"data get entity {husk} Health")
    run('summon spider ~ ~ ~5 {Tags:["fh"],NoAI:1b}')
    run("effect give @e[tag=fh] poison")                     # none of the two
    run("effect give @e[tag=fh] speed 30")                   # both
    run("effect clear @e[tag=fh]")
    run("kill @e[tag=fh]", ticks=25)
    run("kill @e[type=item,distance=..8]")
    # An effect a tag gives: it is there - and of what it does to attributes, what the tag says.
    run('summon pig ~ ~ ~3 {Tags:["fx"],NoAI:1b,Glowing:1b,active_effects:[{id:"minecraft:speed",amplifier:1b,duration:400},'
        '{id:"minecraft:glowing",duration:20,show_particles:0b},{id:"minecraft:nonsense",duration:20},'
        '{id:"minecraft:slowness",amplifier:2b,duration:100,ambient:1b,hidden_effect:{amplifier:0b,duration:300,show_icon:0b}}]}')
    # (Which comes first in the list is the order of a map of the JVM's: each is asked for by its name.)
    speed, slowness = 'active_effects[{id:"minecraft:speed"}]', 'active_effects[{id:"minecraft:slowness"}]'
    run(f"data get entity {fox} {speed}")
    run(f"data get entity {fox} {slowness}", ticks=40)
    run(f"attribute {fox} minecraft:movement_speed get")
    run(f"data get entity {fox} Glowing")
    run(f'data get entity {fox} active_effects[{{id:"minecraft:glowing"}}]', ticks=80)   # over, as is the stronger slowness
    run(f"data get entity {fox} {slowness}")                  # ...what lay under it
    run(f"attribute {fox} minecraft:movement_speed get")
    run("kill @e[tag=fx]", ticks=25)
    run("kill @e[type=item,distance=..8]")
    # A player, whose ticks are its server's loops: each effect is waited for.
    run(f"effect give {name_b} instant_damage", ticks=20)
    run(f"data get entity {name_b} Health")
    step(f"/effect give {name_b} poison 2", lambda: a.say(f"effect give {name_b} poison 2"), until=b_is_rid_of("kPoison"))
    run(f"data get entity {name_b} Health")
    step(f"/effect give {name_b} regeneration 3", lambda: a.say(f"effect give {name_b} regeneration 3"),
         until=b_is_rid_of("kRegeneration"))
    run(f"data get entity {name_b} Health")
    run(f"effect give {name_b} resistance 30 1")
    run(f"damage {name_b} 5", ticks=20)
    run(f"effect give {name_b} absorption 30 0")
    run(f"damage {name_b} 3", ticks=20)
    run(f"data get entity {name_b} AbsorptionAmount")
    run(f"effect give {name_b} fire_resistance 30")
    run(f"damage {name_b} 2 minecraft:on_fire", ticks=20)
    run(f"effect give {name_b} saturation 1 2", ticks=3)
    run(f"data get entity {name_b} foodSaturationLevel")
    run(f"effect give {name_b} glowing 30")
    run(f"effect give {name_b} invisibility 30 0 true")
    step(f"/effect give {name_b} speed 1 3: over one that lasts", lambda: (a.say(f"effect give {name_b} speed 60 0"),
                                                                           a.say(f"effect give {name_b} speed 1 3")),
         until=lambda _log: b_speed_is(0) and b.log[-1][0] != "update_mob_effect" and
         next(kind for kind, _ in reversed(b.log) if kind in ("update_mob_effect", "update_attributes")) == "update_attributes")
    run(f"data get entity {name_b} Health")
    # It dies: none of it is left to who comes back.
    step(f"/kill {name_b}, with effects", lambda: a.say(f"kill {name_b}"), until=gone)
    back(b)
    run(f"data get entity {name_b} active_effects")
    run(f"attribute {name_b} minecraft:movement_speed get")
    run(f"tp {name_b} {home[b]}")
    run("gamemode creative @a")
    if wanted():
        hurting(False)

    # ---- experience: /experience, an orb, what the dead leave
    section("experience")
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run("gamemode creative @a")
    xp = "experience"
    for line in (f"{xp} query @s points", f"{xp} query @s levels", f"{xp} add @s 3", f"{xp} add @s 4 levels", f"{xp} add @a 1 levels",
                 "xp add @a 10 points", f"{xp} add @s 0", f"{xp} add @s 0 levels", f"{xp} query @s points", f"{xp} query @s levels",
                 f"{xp} query {name_b} points", f"{xp} query {name_b} levels",
                 # set: so many points into the level it has, never the whole of it; or the level
                 f"{xp} set @s 6 points", f"{xp} set @s 6", f"{xp} set @s 100 points", f"{xp} set @a 12", f"{xp} set @a 20",
                 f"{xp} set @a 5", f"{xp} set @s 9 levels", f"{xp} set @s 9 levels", f"{xp} set {name_b} 30 levels",
                 f"{xp} query @s points", f"{xp} query {name_b} points", f"{xp} set @s 0", f"{xp} set @s -1", f"{xp} set @s -1 levels",
                 # what a player saves as
                 f"data get entity {name_b} XpLevel", f"data get entity {name_b} XpP", f"data get entity {name_b} XpTotal",
                 f"data get entity {name_b} Score", "data get entity @s XpP", "data get entity @s XpTotal", "data get entity @s Score",
                 # who has a level
                 f"{xp} query @a[level=30,limit=1] levels", f"{xp} query @a[level=..9,limit=1] levels",
                 f"{xp} query @a[level=10..29,limit=1] levels", f"{xp} query @a levels", f"{xp} query @e[limit=1] levels",
                 # points taken away take levels with them; a float's sums, far out
                 f"{xp} add @s -20", f"{xp} query @s levels", f"{xp} query @s points", "data get entity @s XpP",
                 "data get entity @s XpTotal", "data get entity @s Score", f"{xp} add @s -100000", f"{xp} query @s levels",
                 "data get entity @s Score", f"{xp} add @s 1395", f"{xp} query @s levels", "data get entity @s XpP",
                 f"{xp} add @s 2147483647", f"{xp} query @s levels", "data get entity @s XpP", "data get entity @s XpTotal",
                 "data get entity @s Score", f"{xp} add @s 7", "data get entity @s XpTotal", f"{xp} add @s -2147483648",
                 f"{xp} query @s levels", "data get entity @s XpTotal", f"{xp} add @s 2147483647 levels", f"{xp} add @s 5 levels",
                 f"{xp} query @s levels", f"{xp} add @s -2147483648 levels", f"{xp} query @s levels", "data get entity @s XpP",
                 # what is no line of it
                 "xp", f"{xp} add", f"{xp} add @s", f"{xp} add @s 1 kilograms", f"{xp} add @s 1.5", f"{xp} query @s",
                 f"{xp} set @s 3000000000", f"{xp} give @s 3"):
        run(line)
    run(f"{xp} query @s levels", b)
    # ---- an orb: what a tag makes of it, and what `/data get` shows of it tick by tick. More than eight blocks from
    # either bot it lies where it is put; then one that is drawn to A, the nearer of the two - until A has it.
    orb = "@e[type=experience_orb,limit=1]"
    run(f"{xp} set @a 0 levels")
    run(f"{xp} set @a 0 points")
    run("summon experience_orb ~ ~ ~9.5 {Value:7,Count:2}")
    run(f"data get entity {orb}")
    run(f"data get entity {orb}", ticks=17)
    run("kill @e[type=experience_orb]")
    run("summon experience_orb ~ ~1.5 ~9.5 {Value:3,Motion:[0.1d,0.2d,0.05d]}")
    for _ in range(4):
        run(f"data get entity {orb}", ticks=7)
    run("kill @e[type=experience_orb]")
    run("summon experience_orb ~ ~ ~9.5 {}")
    run(f"data get entity {orb}")
    run("summon experience_orb ~ ~ ~9.5 {Value:5,Count:0,Age:5990s,Health:2s}")
    run('data get entity @e[type=experience_orb,nbt={Value:5s},limit=1]', ticks=8)
    run('data get entity @e[type=experience_orb,nbt={Value:5s},limit=1]', ticks=3)        # ...and its five minutes are over
    run("kill @e[type=experience_orb]")

    def has(bot, total: int) -> "callable":
        """until=: the bot was told it has `total` points of experience in all."""
        def told(_log) -> bool:
            for kind, data in reversed(bot.log):
                if kind == "set_experience":
                    r = mc.Reader(bytes.fromhex(data))
                    return (r.f32(), r.svarint(), r.svarint())[2] == total
            return False
        return told

    def gathers(what: str, total: int, action=None, also=None, bot=a) -> None:
        """A step in which the game runs - twenty ticks at a time, for as long as it takes: an orb hops as it appears,
        and how far is drawn - until the bot has been told it has `total` points in all (and `also` holds)."""
        if not wanted():
            return
        mark_a, mark_b = len(a.log), len(b.log)
        if action:
            action()
        for _ in range(300):
            lock.step(20)
            if has(bot, total)(None) and (not also or also(a.log[mark_a:])):
                break
        else:
            raise SystemExit(f"{what}: {bot.name} has not got {total} points")
        steps.append({"step": what, "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{what}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    run("summon experience_orb ~ ~ ~4.5 {Value:3,Count:2}")
    for _ in range(6):
        run(f"data get entity {orb} Pos", ticks=4)
        run(f"data get entity {orb} Motion", ticks=0)
    gathers("...A has it (orbs)", 6)
    run(f"{xp} query @s points")
    run(f"data get entity {orb}")
    # ...and one a spectator stands beside: nobody to it - it is drawn to B, further off.
    run("gamemode spectator")
    run("summon experience_orb ~ ~ ~1 {Value:9}")
    run(f"data get entity {orb} Motion", ticks=10)
    run(f"data get entity {orb} Pos", ticks=10)
    gathers("...B has it (orbs)", 19, bot=b)      # (the ten points it was given, and these nine)
    run("gamemode creative")
    # ---- B dies with thirty levels and a bit: a hundred points lie where it fell, and are A's - it comes back with none.
    run(f"gamemode survival {name_b}")
    run(f"{xp} set {name_b} 30 levels")
    run(f"{xp} set {name_b} 50 points")
    if wanted():
        hurting(True)
        gathers(f"/kill {name_b} (orbs)", 106, lambda: a.say(f"kill {name_b}"), also=gone)
        run(f"data get entity {name_b} XpLevel")
        back(b)
        hurting(False)
    run(f"{xp} query {name_b} levels")
    run(f"{xp} query {name_b} points")
    run(f"data get entity {name_b} Score")
    run(f"{xp} set @a 0 levels")
    run(f"{xp} set @a 0 points")
    run("gamemode creative @a")

    # ---- another dimension: `execute in <dimension> run tp`, what the player who goes is told (ServerPlayer.teleport,
    # of a TeleportTransition into another level: the new level and all that is said of it again, in its order), what
    # the one it left is shown, and where the dead come back (PlayerList.respawn) - in the dimension of their place.
    # (Vanilla's nether and end are real terrain, this server's not: the places in the nether are over its roof, in the
    # air on both; a player's body is its client's, and the bots do not move. Places are written out in full - the
    # same on both servers - and every line names one of its own, so that every step's name is its own.)
    section("dimension")
    nx, ny, nz = _nether_spot(origin)
    if wanted():
        # Where the dead come back to: the world's spawn, beside the spot - each world's own is given back afterwards
        # (and respawn_radius is 0: section spawn). Hurt is what stays hurt: no healing by itself.
        was = next(spawn for name, spawn in reversed(a.log) if name == "set_default_spawn_position")
        r_was = mc.Reader(bytes.fromhex(was))
        world_spawn = (r_was.str(), mc.unpack_block_pos(r_was.u64()), r_was.f32(), r_was.f32())
        type_on_console("difficulty normal")
        type_on_console("gamerule minecraft:natural_health_regeneration false")
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    run("clear @a")

    def got_burst(*bots):
        """Each of these was sent a `respawn` and, behind it, the slot it holds - the end of what
        ServerPlayer.teleport says (behind which the command's answer comes in the same loop)."""
        marks = {bot: len(bot.log) for bot in bots}

        def done(_log) -> bool:
            for bot, m in marks.items():
                names = [n for n, _ in bot.log[m:]]
                if "respawn" not in names or "set_held_slot" not in names[names.index("respawn"):]:
                    return False
            return True
        return done

    def loaded(*bots):
        """until=: the chunks of each one's new level have come, and it has said that it is in it and where (as a
        client does: player_loaded), and four loops have passed since - who stands there is shown a loop or two after
        the chunk it stands in, by either server."""
        told, after = set(), [0]

        def done(_log) -> bool:
            for bot in bots:
                if bot in told or bot.watch.centre is None or mc.view_chunks(*bot.watch.centre, VIEW) - bot.watch.chunks:
                    continue
                bot.c.send_together(("player_loaded", b""), ("move_player_status_only", b"\x01"))
                told.add(bot)
            if len(told) < len(bots):
                return False
            after[0] += 1
            return after[0] > 4
        return done

    def burst(line: str, *bots, by=a) -> None:
        """The line, and what the server is sent then is read until the change of dimension is there - before any
        tick is asked for: a vanilla server runs a command in a later loop than the one that read it
        (ServerGamePacketListenerImpl.handleChatCommand: a chain of futures), and what keeps step takes a sprint's
        ticking_step, and a mark's ticking_state, for its own (pace.py). So: pings, not marks."""
        arrived, end = got_burst(*bots), time.time() + 30
        by.say(line)
        while not arrived(None):
            if time.time() > end:
                raise SystemExit(f"/{line}: no change of dimension came")
            lock._pongs()

    def cross(line: str, ticks: int = 5, bots=(a,), by=a) -> None:
        """A line - A's, or `by`'s - that sends `bots` into another dimension: all they are told up to where they are
        in it."""
        step(("" if by is a else "B: ") + "/" + line, lambda: burst(line, *bots, by=by), ticks=ticks,
             until=loaded(*bots) if wanted() else None)

    # What /execute has of its own: incomplete, unknown, the dimension that is none, and `run` that goes on.
    run("execute")
    run("execute run")
    run("execute in")
    run("execute in minecraft:the_end")
    run("execute in minecraft:the_end run nonsense")
    run("execute in minecraft:nowhere run tp @s 0 80 0")
    run("execute run seed")
    run("execute in minecraft:overworld run seed")    # the dimension it is in
    run("execute in minecraft:the_nether run seed")   # (ours: only /tp reaches into another dimension yet)
    run("execute as @s run seed")
    run(f"execute in minecraft:overworld run tp @s {ox + 4}.5 {oy} {oz}.5")     # the same dimension: a teleport as any

    def there(k: int) -> str:
        return f"{nx + k}.5 {ny} {nz}.5"

    def home_a(yaw: int) -> str:
        return f"{ox}.5 {oy} {oz}.5 {yaw} 0"
    run(f"tp @s {home[a]}")
    # Into the nether, to a place and a way to face; who saw A sees it no more, and has it in the tab list still.
    cross(f"execute in minecraft:the_nether run tp @s {there(0)} 90 10")
    run("list")
    run("list", b)
    run("tp @s ~ ~1 ~")                               # in the nether, a teleport as any
    # What is to be got on has to be in the same level (RideCommand: ERROR_WRONG_DIMENSION): B is at home still.
    run("summon marker ~ ~ ~3 {UUID:[I;5,6,7,9]}")     # (which no client is told of)
    run(f"ride {name_b} mount 00000005-0000-0006-0000-000700000009")
    run("kill 00000005-0000-0006-0000-000700000009")
    # "~" of another dimension: a block of the nether is eight of the overworld (DimensionType.getTeleportationScale).
    cross("execute in minecraft:overworld run tp @s ~ ~ ~")
    cross("execute in minecraft:the_nether run tp @s ~ ~ ~ ~10 ~-5")
    # ...turned to face a place, behind the burst; next to B again.
    cross(f"execute in minecraft:overworld run tp @s {ox}.5 {oy} {oz}.5 facing {ox + 2}.5 {oy + 1} {oz + 3}.5")
    run(f"tp @s {home_a(0)}")

    # What its menus hold goes back into its inventory: two on the cursor, one in the crafting grid.
    diamond = mc.ITEM["kDiamond"]
    step("A is given three diamonds", lambda: a.give(36, "kDiamond", 3))
    step("A takes them on its cursor", lambda: a.click(36, 0, PICKUP, changed={36: None}, carried=(diamond, 3)))
    step("...and puts one in the crafting grid", lambda: a.click(1, 1, PICKUP, changed={1: (diamond, 1)}, carried=(diamond, 2)))
    cross(f"execute in minecraft:the_nether run tp @s {there(1)}")
    cross(f"execute in minecraft:overworld run tp @s {home_a(1)}")
    # A chest that is open as it goes, with the diamonds of the hotbar on the cursor of the chest's menu.
    run(f"setblock {ox} {oy} {oz + 2} chest")
    window = [0]

    def open_chest():
        a.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(ox, oy, oz + 2) + mc.varint(1) +
                 struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(4001))
    opened = len(a.log)
    step("A opens the chest", open_chest, until=lambda log: any(n == "open_screen" for n, _ in a.log[opened:]))
    if wanted():
        window[0] = mc.Reader(bytes.fromhex(next(d for n, d in a.log[opened:] if n == "open_screen"))).varint()

    def take_from_chest_menu():
        body = mc.varint(window[0]) + mc.varint(a.state_id) + struct.pack(">hb", 54, 0) + mc.varint(PICKUP)
        body += mc.varint(1) + struct.pack(">h", 54) + mc.hashed_stack(None)
        a.c.send("container_click", body + mc.hashed_stack((diamond, 3)))
    step("A takes the diamonds of its hotbar on the chest menu's cursor", take_from_chest_menu)
    # (The end: frozen for as long as A is there - a game that ticks there begins the dragon's fight, which ours has not.)
    cross("execute in minecraft:the_end run tp @s 0.5 80 0.5", ticks=0)
    cross(f"execute in minecraft:the_nether run tp @s {there(2)}")       # from the end, straight into the nether
    cross(f"execute in minecraft:overworld run tp @s {home_a(2)}")
    run("clear @s")

    # What is said again in the new level: an effect, health that is not whole, experience.
    run("effect give @s minecraft:strength infinite 1")
    run("damage @s 3 minecraft:out_of_world", ticks=20)
    run("experience add @s 100")
    cross(f"execute in minecraft:the_nether run tp @s {there(3)}")
    cross(f"execute in minecraft:overworld run tp @s {home_a(3)}")
    run("effect clear @s")
    run("experience set @s 0 points")
    run("experience set @s 0 levels")

    # Two by one command; B an operator, who reads what A did behind its own arrival. Into chunks nobody has been
    # near, both ways: who comes into chunks that are not loaded is shown at once who is there, and shown to them
    # (ChunkMap.addEntity: a chunk that is not loaded is not one a player waits for, isChunkTracked) - where what
    # stands in a loaded chunk is shown with the chunk, a tick later. And a vanilla server lets go of a chunk when
    # its last player leaves, where this one keeps it for a while (chunk-unload-seconds): only chunks that never
    # were loaded are the same on both.
    if wanted():
        type_on_console(f"op {name_b}")
    cross(f"execute in minecraft:the_nether run tp @a {nx + 300}.5 {ny} {nz}.5", bots=(a, b))
    cross(f"execute in minecraft:overworld run tp @a {ox + 2400}.5 {oy} {oz}.5 4 0", bots=(a, b))
    # Home again, each by itself. B first, while it may: A sees it go and - an operator - reads what B did, in
    # that order. Then A, to where B stands.
    cross(f"execute in minecraft:the_nether run tp @s {there(6)}", bots=(b,), by=b)
    cross(f"execute in minecraft:overworld run tp @s {home[b]}", bots=(b,), by=b)
    if wanted():
        type_on_console(f"deop {name_b}")
    cross(f"execute in minecraft:the_nether run tp @s {there(4)}")
    cross(f"execute in minecraft:overworld run tp @s {home_a(4)}")

    # Who dies comes back in the dimension of its place: none of its own - the world's spawn, in the overworld; one
    # /spawnpoint gave it in the nether - there; that place with no room - the world's spawn, and told so first.
    # (A dead body falls on a vanilla server, and a player's does not on ours: each dies standing on a block.)
    run(f"setworldspawn {ox + 6} {oy} {oz + 2}")

    def respawns() -> None:
        """The death screen's button, and what it sends read up to the menu - by pings, as burst() reads."""
        mark, end = len(a.log), time.time() + 30
        a.c.send("client_command", mc.varint(0))
        while True:
            names = [n for n, _ in a.log[mark:]]
            if "respawn" in names and "container_set_content" in names[names.index("respawn"):]:
                return
            if time.time() > end:
                raise SystemExit("A pressed respawn: it did not come back")
            lock._pongs()

    def dies_away(where: str) -> None:
        step(f"/kill @s ({where})", lambda: a.say("kill @s"), ticks=25)
        step(f"A presses respawn ({where})", respawns, until=loaded(a) if wanted() else None)

    cross(f"execute in minecraft:the_nether run tp @s {there(12)}")
    run(f"setblock {nx + 12} {ny - 1} {nz} stone")
    dies_away("in the nether, with no place of its own")
    cross(f"execute in minecraft:the_nether run tp @s {nx}.5 {ny + 9} {nz}.5")
    run(f"spawnpoint @s {nx} {ny + 9} {nz}")
    cross(f"execute in minecraft:overworld run tp @s {home_a(5)}")
    dies_away("in the overworld, with its place in the nether")
    run("tp @s ~ ~2 ~")                               # (out of the way of the block, in the nether - and in the same chunk)
    run(f"setblock {nx} {ny + 9} {nz} stone")
    cross(f"execute in minecraft:overworld run tp @s {home_a(6)}")
    dies_away("in the overworld, its place in the nether filled")
    # Who is dying is sent as anybody is: ServerPlayer.teleport asks "if (isRemoved()) return null" and no more.
    # A is killed and, its twenty ticks of dying not through, sent into the nether by B (an operator for it); its
    # death ends there, and it comes back to the world's spawn.
    if wanted():
        type_on_console(f"op {name_b}")
    step("/kill @s (to be sent on while it dies)", lambda: a.say("kill @s"), ticks=2)
    # (Not cross(): that waits for the chunks of A's view, and one whose death ends has none - ChunkMap.removeEntity.
    # And one step to the end of its death: a player dies by the server's loops, which a frozen game does not count.)
    sends = f"execute in minecraft:the_nether run tp {name_a} {there(14)}"
    step("B: /" + sends, lambda: burst(sends, a, by=b), ticks=25)
    step("A presses respawn (having died on in the nether)", respawns, until=loaded(a) if wanted() else None)
    if wanted():
        type_on_console(f"deop {name_b}")
    run(f"tp @s {home[a]}")

    # ---- by a portal (server/portals.cpp): Entity.handlePortal and the three blocks' getPortalDestination. A is in
    # creative mode - a nether portal takes it at once (players_nether_portal_creative_delay), in a game that stands
    # too: a player's tick is its connection's.
    def through(line: str, note: str) -> None:
        step(f"/{line} ({note})", lambda: burst(line, a), ticks=5, until=loaded(a) if wanted() else None)
    px, pz = nx + 21, nz + 4
    # (A waits in the chunk the portal will stand in - a spot's corner is a multiple of 32, the nether's of 4: what a
    # teleport into another chunk tells a client of its view is no part of this.)
    cross(f"execute in minecraft:the_nether run tp @s {nx + 20}.5 {ny} {nz + 6}.5")
    run("gamemode creative")
    run(f"fill {px - 1} {ny - 1} {pz} {px + 2} {ny + 3} {pz} minecraft:obsidian")
    run(f"fill {px} {ny} {pz} {px + 1} {ny + 2} {pz} minecraft:air")
    run(f"setblock {px} {ny} {pz} minecraft:fire")
    # (A wall a block behind the portal's plane, for the golem below.)
    run(f"fill {px - 1} {ny} {pz + 1} {px + 2} {ny + 2} {pz + 1} minecraft:stone")
    # Out of the nether, where no portal is: one is built on the flat world's ground, eight times as far out
    # (PortalForcer.createPortal) - and A stands in it as far along as it stood in the one it left by.
    through(f"tp @s {px + 1}.25 {ny} {pz}.5", "into the nether's portal: a new one in the overworld")
    # ...out of it for longer than its cooldown, and in again: back by the portal that is there.
    run("tp @s ~ ~ ~2", ticks=14)
    # What flies is taken by a portal ahead of what it hit behind it (ThrowableProjectile.tick: applyEffectsFromBlocks,
    # super.tick - handlePortal -, isAlive; AbstractArrow.stepMoveAndHit the same): with its second tick it comes to the
    # portal and to a wall that touches it, and is gone without having been heard to hit that (entity event 3, an arrow's
    # sound). (The portal's block begins at -2.5. A snowball from -4.35 reaches to -2.74 with its first tick, an arrow to -2.60:
    # an eighth and a quarter of a block ahead of its middle.) Where it comes out is the nether's own wall, and neither lasts
    # there (life: a minute in the ground is over).
    run("fill ~-2 ~ ~-1 ~2 ~2 ~-1 minecraft:stone")
    run("summon minecraft:snowball ~ ~1.5 ~-4.35 {Motion:[0.0d,0.0d,1.5d]}", ticks=6)
    run("summon minecraft:arrow ~ ~1.5 ~-4.35 {Motion:[0.0d,0.0d,1.5d],life:1199s}", ticks=6)
    run("fill ~-2 ~ ~-1 ~2 ~2 ~-1 minecraft:air")
    # What is no player goes through at once, and what lives comes out in the middle of the portal's plane
    # (LivingEntity.getRelativePortalPosition) - or as near it as it has room: an iron golem is wider than a block,
    # and the wall is a block behind the plane (PortalShape.findCollisionFreePosition). A finds it there.
    run("summon minecraft:iron_golem ~ ~ ~-2 {NoAI:1b}", ticks=10)
    through("tp @s ~ ~ ~-2", "into the overworld's portal: back by the one in the nether")
    cross(f"execute in minecraft:overworld run tp @s {home_a(7)}")
    # The end's portal takes whoever is in it at once, whatever its game mode: onto the platform under (100, 49, 0),
    # turned west.
    run("gamemode survival")
    run(f"setblock {ox + 6} {oy} {oz + 6} minecraft:end_portal")
    through(f"tp @s {ox + 6}.5 {oy} {oz + 6}.5", "into the end's portal")
    # ...and out of the end for the first time: the credits, and back whole when its client asks.
    run("setblock 100 49 2 minecraft:end_portal")
    step("/tp @s 100.5 49 2.5 (into the end's portal home: the credits)", lambda: a.say("tp @s 100.5 49 2.5"), ticks=10)
    step("A asks to come back from the credits", respawns, until=loaded(a) if wanted() else None)
    # The second time it is a portal as any: to where it would come back to.
    cross("execute in minecraft:the_end run tp @s 100.5 49 0.5")
    through("tp @s 100.5 49 2.5", "into the end's portal home, having seen the credits")
    run(f"tp @s {home_a(8)}")

    # ---- commands that reach into another dimension (server/commands/errands.cpp): whom a selector names may be anywhere
    # (EntitySelector.findEntities), and `execute in` makes another level the command's. A is in the nether, B at
    # home in the overworld; a line of A's is answered when the other game has said its part - within the step.
    def reach(line: str, ticks: int = 10) -> None:
        step(f"/{line}{REACHES}", lambda: a.say(line), ticks=ticks)
    run("gamemode creative")                                  # (a bot does not fall: one that may not fly is kicked)
    # (Far from the portal and the golem beside it: what A is shown as it arrives is no part of this.)
    cross(f"execute in minecraft:the_nether run tp @s {there(-304)}")
    reach(f"give {name_b} minecraft:diamond 2")
    reach("give @a minecraft:stone 1")
    reach(f"experience add {name_b} 5 points")
    reach("experience add @a 3 levels")
    reach(f"experience query {name_b} points")
    reach(f"experience set {name_b} 1 levels")
    reach(f"effect give {name_b} minecraft:speed 30 1")
    reach("effect give @a minecraft:haste 20")
    reach(f"effect clear {name_b} minecraft:speed")
    reach("effect clear @a")
    reach("effect clear @a")                                  # nothing to take, of anybody
    reach(f"clear {name_b} minecraft:diamond 1")
    reach("clear @a minecraft:stone")
    reach("clear @a minecraft:stone")                         # nothing found on either
    reach(f"item replace entity {name_b} weapon.offhand with minecraft:stone 3")
    reach(f"item replace entity @s weapon.offhand from entity {name_b} weapon.offhand")
    reach("item fill entity @a hotbar.8 with minecraft:bone")
    reach('item modify entity @a hotbar.8 {type:"minecraft:set_count",count:5}')
    reach(f"data get entity {name_b} Inventory")
    reach("item replace entity @a mob.inventory.0 with minecraft:bone")         # no slot of either
    reach("item replace entity @a armor.chest with minecraft:bone")             # ...and none that takes it
    reach("item override entity @a weapon.offhand with minecraft:air")
    reach("clear @a minecraft:bone")
    reach(f"msg {name_b} over there")
    reach(f"gamemode adventure {name_b}")
    reach("gamemode creative @a")                             # B's; A's is that already
    reach(f"spawnpoint {name_b}")                             # B's place to come back to is in the nether now
    reach(f"spawnpoint {name_b} {ox} {oy} {oz}")              # ...as the source's level says, whatever the place
    reach("say hello @a")
    reach(f"kill {name_b} extra")                             # (no such line)
    # The level of a command: a block of the overworld, set and asked from the nether.
    reach(f"execute in minecraft:overworld run setblock {ox + 3} {oy} {oz + 3} minecraft:stone")
    reach(f"execute in minecraft:overworld run setblock {ox + 3} {oy} {oz + 3} minecraft:air")
    reach("execute in minecraft:overworld run experience query @s levels")     # its own entity is A, in the nether
    reach("execute in minecraft:overworld run seed")
    # To an entity that is elsewhere: into its level, to where it stands.
    step(f"/tp {name_b} @s (B is taken to A, into the nether)", lambda: burst(f"tp {name_b} @s", b), ticks=10,
         until=loaded(b) if wanted() else None)
    step(f"B is sent home", lambda: burst(f"execute in minecraft:overworld run tp {name_b} {home[b]}", b), ticks=10,
         until=loaded(b) if wanted() else None)
    cross(f"tp {name_b}")                                     # A to B: out of the nether

    # ---- who looks through what leaves for another dimension goes the same way and has its own eyes again there
    # (Entity.teleportSpectators); `/spectate` of what is elsewhere takes the spectator to it (ServerPlayer.setCamera);
    # a pearl brings its owner to where it landed, from any dimension (ThrownEnderpearl.onHit).
    def lands(bot):
        """until=: the bot was sent into another dimension in one of the step's ticks, and is loaded there."""
        arrived, there_ = got_burst(bot), loaded(bot)
        return lambda log: arrived(None) and there_(log)
    run(f"gamemode spectator {name_b}")
    run(f"spectate @s {name_b}")                              # B looks through A
    # (To a place nobody was at: a vanilla server lets go of a level's chunks when its last player leaves, this one
    # keeps them a while - and who stands in a chunk that is there is shown with the chunk, not with the arrival.)
    cross(f"execute in minecraft:the_nether run tp @s {there(-400)}", bots=(a, b))
    cross(f"execute in minecraft:overworld run tp @s {home_a(10)}")   # (B stays: it looks through nobody now)
    step(f"/spectate @s {name_b} (B is taken to A, out of the nether)", lambda: burst(f"spectate @s {name_b}", b), ticks=10,
         until=loaded(b) if wanted() else None)
    run(f"tp {name_b} {home[b]}")                             # its own eyes again
    cross(f"execute in minecraft:the_nether run tp @s {there(-304)}")
    reach(f"gamemode creative {name_b}")
    run(f"setblock {nx - 302} {ny - 1} {nz} minecraft:stone")
    owner = ",".join(str(v) for v in struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name_b))))
    pearl = f"summon minecraft:ender_pearl {nx - 302}.5 {ny + 1} {nz}.5 {{Owner:[I;{owner}],LeftOwner:1b,Motion:[0.0d,-0.5d,0.0d]}}"
    step(f"a pearl of B's lands beside A{REACHES}", lambda: a.say(pearl), ticks=12, until=lands(b) if wanted() else None)
    step("B is sent home from its pearl", lambda: burst(f"execute in minecraft:overworld run tp {name_b} {home[b]}", b), ticks=10,
         until=loaded(b) if wanted() else None)
    # ...and in its own, two hundred blocks from anybody: it holds the chunks it flies through. (How many ticks it waits for those
    # is each server's own: what is compared is where it takes B.)
    if wanted():
        mark = len(b.log)
        a.say(f"execute in minecraft:overworld run summon minecraft:ender_pearl {ox + 2}.5 {oy + 200} {oz}.5 "
              f"{{Owner:[I;{owner}],LeftOwner:1b,Motion:[3.0d,0.0d,0.0d]}}")
        end = time.time() + 60
        while not any(name == "player_position" for name, _ in b.log[mark:]):
            if time.time() > end:
                raise SystemExit("a pearl that flies far away never landed")
            lock.step(10)
        steps.append({"step": "a pearl of B's lands far from anybody", "section": current[0], "A": [],
                      "B": [x for x in b.log[mark:] if x[0] == "player_position"]})
        lock.chunks(b)
    run(f"execute in minecraft:overworld run tp {name_b} {home[b]}")
    if wanted():
        lock.chunks(b)
    run(f"setblock {nx - 302} {ny - 1} {nz} minecraft:air")
    cross(f"execute in minecraft:overworld run tp @s {home_a(11)}")
    run("effect clear @a")
    run(f"experience set @a 0 levels")
    run(f"experience set @a 0 points")
    run(f"clear {name_b} minecraft:diamond")
    run(f"spawnpoint {name_b} {ox + 2} {oy} {oz}")
    run(f"tp @s {home_a(9)}")
    run("gamemode survival")
    if wanted():
        type_on_console("difficulty peaceful")
        type_on_console("gamerule minecraft:natural_health_regeneration true")
        dimension, (x, y, z), yaw, pitch = world_spawn
        type_on_console(f"setworldspawn {x} {y} {z} {yaw!r} {pitch!r}")

    # ---- a bed where its dimension's rule says a click destroys it (BedRule.destroy_on_use: the nether's and the end's,
    # dimension_type/*.json). B - an operator for it, in creative mode but where it clicks - goes by itself and clicks:
    # a bed of straw is heard and gone; a coloured one is gone and blows up at the middle of where its head was. What
    # is left (a floor of barriers, which no blast breaks and no fire stands on: where a blast puts fire is drawn),
    # what B is hurt by and how much (a resistance leaves it a fifth of a blast; it is healed whole before it goes
    # on), and what it is shown of the blast. (A stays at home: chunks it has left are let go of by a vanilla server
    # and kept by this one, and who comes back into them is shown in another order - see the section dimension.)
    section("bed_rule")
    if wanted():
        type_on_console("difficulty normal")
        type_on_console("gamerule minecraft:natural_health_regeneration false")
        type_on_console(f"op {name_b}")
    bed_clicks = [5000]

    def bed_click(x: int, y: int, z: int) -> None:
        bed_clicks[0] += 1
        b.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(x, y, z) + mc.varint(1) + struct.pack(">fff", 0.5, 0.5, 0.5) +
                 b"\x00\x00" + mc.varint(bed_clicks[0]))

    def beds_in(dimension: str, x: int, y: int, z: int, beds: tuple) -> None:
        """The foot at (x, y, z), the head south of it, and B four blocks north of the foot. `beds`: (block, the half B
        clicks - 0 the foot, 1 the head - and what becomes of it)."""
        cross(f"execute in minecraft:{dimension} run tp @s {x}.5 {y} {z - 4}.5 0 0", bots=(b,), by=b)
        run(f"fill {x - 2} {y - 1} {z - 6} {x + 2} {y - 1} {z + 2} minecraft:barrier", b)
        run("gamemode survival", b)
        for block, half, what in beds:
            run(f"setblock {x} {y} {z} minecraft:{block}[facing=south]", b)
            run(f"setblock {x} {y} {z + 1} minecraft:{block}[facing=south,part=head]", b)
            step(f"B clicks the {('foot', 'head')[half]} of {what} ({dimension})", lambda: bed_click(x, y, z + half))
        run("effect give @s minecraft:instant_health 1 4 true", b)
        run("gamemode creative", b)
    (bx, by, bz), (ex, ey, ez) = _bed_places(origin)
    run(f"gamemode creative {name_b}")
    run(f"effect give {name_b} minecraft:resistance infinite 3 true")
    beds_in("the_nether", bx, by, bz, (("straw_bed", 1, "a bed of straw: heard, and gone"), ("red_bed", 0, "a bed: it blows up")))
    beds_in("the_end", ex, ey, ez, (("red_bed", 1, "a bed: it blows up"),))
    # (Home with no word to the operators of what it did: who comes back into a level is shown to those there behind
    # what they are told of it from the level it left - docs/conventions/dimensions.md, "Where this differs from vanilla".)
    if wanted():
        type_on_console("gamerule minecraft:send_command_feedback false")
    cross(f"execute in minecraft:overworld run tp @s {home[b]}", bots=(b,), by=b)
    if wanted():
        type_on_console("gamerule minecraft:send_command_feedback true")
    run(f"effect clear {name_b}")
    if wanted():
        type_on_console(f"deop {name_b}")
        type_on_console("difficulty peaceful")
        type_on_console("gamerule minecraft:natural_health_regeneration true")

    # ---- /bossbar (BossBarCommands): every way of writing it, what it refuses, what it answers - and what A and B have on
    # their screens for it (boss_event), a third who joins, one who dies and one who goes to another dimension.
    section("bossbar")
    BARS = ("first", "minecraft:second", "probe:bars/third", "probe:fourth", "a:b", "minecraft:sixth")
    if wanted():
        for bar in BARS:                              # (a vanilla world keeps them: what a recording that broke off left)
            type_on_console(f"bossbar remove {bar}")
    run("bossbar list")                               # none
    run("bossbar")
    run("bossbar add")
    run("bossbar add first")
    run("bossbar add First hi")
    run('bossbar add first "The first"')
    run('bossbar add minecraft:first "Another"')      # it is there
    run("bossbar add first {nonsense:1}")
    run("bossbar list", b)                            # not an operator's
    run("bossbar list")                               # one
    run('bossbar add second {text:"The ",color:"red",extra:[{text:"second",bold:true},{translate:"block.minecraft.stone"}]}')
    run('bossbar add probe:bars/third {translate:"chat.square_brackets",with:[{text:"3",color:"aqua"}],hover_event:{action:"show_text",value:"three"}}')
    run('bossbar add probe:fourth ""')
    run('bossbar add a:b ["five ",{text:"bars"}]')
    run("bossbar add sixth six")
    run("bossbar list")                               # in the order of a map by their ids
    for line in ("/bossbar ", "/bossbar set ", "/bossbar get f", "/bossbar remove probe:", "/bossbar remove b", "/bossbar add ",
                 "/bossbar set first ", "/bossbar set first color ", "/bossbar set first style n", "/bossbar get first ",
                 "/bossbar set first visible "):
        step("A asks what could follow: " + line, lambda line=line: a.suggest(line), ticks=3)
    # ---- one that nobody sees
    for what in ("value", "max", "visible", "players"):
        run(f"bossbar get first {what}")
    run("bossbar get first name")
    run("bossbar get nowhere value")
    run("bossbar set nowhere value 1")
    run("bossbar set nowhere players @a")
    run("bossbar remove nowhere")
    run("bossbar set first players")                  # nobody: it has none
    run("bossbar set first players Nobody")
    run("bossbar set first players @e")               # not only players
    run("bossbar set first players @a[gamemode=adventure]")
    # ---- shown
    run(f"bossbar set first players {name_a}")
    run(f"bossbar set first players {name_a} ")
    run("bossbar set first players @s")               # it has that one
    run("bossbar set first players @a")
    run("bossbar get first players")
    run("bossbar set first value 25")
    run("bossbar set first value 25")
    run("bossbar get first value")
    run("bossbar set first value -1")
    run("bossbar set first value 2147483647")         # over the most: a full bar
    run("bossbar set first value 100")                # ...as this is: nobody is told
    run("bossbar set first value 33")
    run("bossbar set first max 0")
    run("bossbar set first max 100")
    run("bossbar set first max 7")
    run("bossbar set first value 3")
    run("bossbar set first max 2147483647")
    run("bossbar get first max")
    run("bossbar set first value 0")
    run("bossbar set first max 200")
    run("bossbar set first value 100")
    run('bossbar set first name "The first"')         # it is called that
    run('bossbar set first name {text:"The first"}')  # ...and so it is here
    run('bossbar set first name {text:"The first",italic:true}')
    run('bossbar set first name {text:"One",extra:[" of many"],hover_event:{action:"show_text",value:{text:"h",extra:["i"]}}}')
    run("bossbar set first name")
    for colour in ("white", "pink", "blue", "red", "green", "yellow", "purple", "purple", "white", "black"):
        run(f"bossbar set first color {colour}")
    for style in ("progress", "notched_6", "notched_10", "notched_12", "notched_20", "notched_20", "notched_7"):
        run(f"bossbar set first style {style}")
    # ---- hidden: nobody is told of what changes, and who is added or taken off either, until it is seen again
    run("bossbar set first visible true")
    run("bossbar set first visible false")
    run("bossbar set first visible false")
    run("bossbar get first visible")
    run("bossbar set first value 40")
    run("bossbar set first color green")
    run('bossbar set first name "Hidden"')
    run(f"bossbar set first players {name_b}")
    run("bossbar set first visible true")
    run("bossbar get first visible")
    run("bossbar set first players @a")
    run(f"bossbar set first players {name_a}")
    run("bossbar set first players")
    run("bossbar get first players")
    # ---- several, and who goes and comes back
    for bar in BARS:
        run(f"bossbar set {bar} players @a")
    run("bossbar set second visible false")
    if wanted():
        name_d = (name_a + "D")[:16]
        for turn in ("comes, is shown them and leaves", "comes back to them"):
            mark_a, mark_b = len(a.log), len(b.log)
            d = Prober(port, name_d)
            d.begin(lock)
            lock.step(3)
            for bar in ("first", "a:b", "probe:fourth", "minecraft:second", "minecraft:sixth"):
                a.say(f"bossbar set {bar} players @a")
                lock.step(3)
            a.say("bossbar set first value 55" if "back" in turn else "bossbar set first value 60")
            lock.step(3)
            lock.leave(d)
            d.c.close()
            lock.step(3)
            a.say("bossbar get first players")        # (it is a player of the bar's, and none that is online)
            lock.step(3)
            steps.append({"step": f"D {turn}", "section": current[0], "A": a.log[mark_a:], "B": b.log[mark_b:], "C": d.log})
        type_on_console("difficulty normal")
    run("bossbar set first players @a")               # one fewer: that is another list
    if wanted():
        step(f"/kill {name_b} (it has bars)", lambda: a.say(f"kill {name_b}"), until=gone)
        run("bossbar set first value 70")             # ...a dead one's client hears of them
        back(b)
        type_on_console("difficulty peaceful")
    run("bossbar set first value 71")
    run("gamemode creative @a")
    run(f"tp {name_b} {home[b]}")
    # ---- A goes to the nether: what it has on its screen stays, and it changes them for everybody from there
    cross(f"execute in minecraft:the_nether run tp @s {there(-504)}")
    run("bossbar set first value 72", ticks=10)
    run("bossbar get first players", ticks=10)
    run(f"bossbar set first players {name_b}", ticks=10)
    run("bossbar set first players @s", ticks=10)
    run("bossbar set first players @a", ticks=10)
    run("execute in minecraft:overworld run bossbar set first players @s", ticks=10)
    run('execute in minecraft:overworld run bossbar add here "In between"', ticks=10)
    run("bossbar set here players @a", ticks=10)
    run("bossbar remove here", ticks=10)
    run("bossbar set second visible true", ticks=10)
    cross(f"execute in minecraft:overworld run tp @s {home_a(12)}")
    run("bossbar set second value 1")
    for bar in BARS:
        run(f"bossbar remove {bar}")
    run("bossbar list")
    if wanted():
        on_console("bossbar list")
        on_console('bossbar add first "The console"')
        on_console("bossbar set first players @a")
        on_console("bossbar get first players")
        on_console("bossbar remove first")

    # ---- /item. (A slot source or a modifier that cannot be read is told in DataFixerUpper's words, which are not ours: those lines
    # are the unit test's.) What each did is asked of the server: what a client is told of a slot is the inventory probe's.
    section("item")
    box, frame = f"{ox + 4} {oy} {oz + 2}", f"{ox + 4} {oy} {oz + 5}"
    run("clear @a")
    run(f"tp @s {home[a]}")
    run(f"tp {name_b} {home[b]}")
    for line in ("/item ", "/item replace ", "/item replace entity @s ", "/item replace entity @s weapon", "/item replace entity @s crafting.",
                 "/item replace entity @s weapon ", "/item replace entity @s weapon from ", "/item modify entity @s weapon "):
        step("A asks what could follow: " + line, lambda line=line: a.suggest(line), ticks=3)
    run("item")
    run("item replace entity @s")
    run("item replace entity @s weapon")
    run("item replace entity @s weapon with")
    run("item replace entity @s weapon with stone", b)            # not an operator's
    run("item replace entity @s weapon with stone 100")
    run("item replace entity @s weapon with stone 65")
    run("item replace entity @s weapon with diamond_sword 2")
    run("item replace entity @s container.54 with stone")         # no such name: one of a data pack's, then
    run("item replace entity @s nonsense:pack with stone")
    run("item modify entity @s weapon nonsense:pack")
    run("item replace entity Nobody weapon with stone")
    # A player's, one name of each kind; and what each of the three does with one stack.
    PLAYERS = ("contents", "container.35", "hotbar.8", "inventory.0", "enderchest.26", "weapon", "weapon.offhand", "armor.head", "armor.chest",
               "armor.legs", "armor.feet", "armor.body", "saddle", "player.cursor", "horse.0", "mob.inventory.0", "container.36",
               "enderchest.*", "armor.*", "weapon.*")
    for name in PLAYERS:
        run(f"item replace entity @s {name} with stone 2")
        run(f"item replace entity @s {name} with air")
    run("item replace entity @s player.crafting.3 with oak_log")
    run("item replace entity @s player.crafting.3 with air")
    for what, slot in (("iron_boots", "feet"), ("elytra", "chest"), ("carved_pumpkin", "head"), ("saddle", "chest"), ("iron_boots", "legs")):
        run(f"item replace entity {name_b} armor.{slot} with {what}")
    run(f"item override entity {name_b} armor.* with air")
    for how in ("replace", "fill", "override"):
        run("item fill entity @s hotbar.* with dirt 3")
        run(f"item {how} entity @s hotbar.* with apple 2")
        run("data get entity @s Inventory")
    run("item override entity @s hotbar.* with air")
    run("item replace entity @a weapon with stone")               # two
    run("item replace entity @a weapon from entity @s weapon.offhand")
    run("item replace entity @a armor.chest with stone")
    run("item replace entity @a mob.inventory.* with stone")
    if wanted():
        on_console(f"item replace entity {name_a} weapon with stone 7")
        on_console("item replace entity @s weapon with stone")
    # A block's: how many it has, and what is none.
    for block, size in (("chest", 27), ("barrel", 27), ("shulker_box", 27), ("hopper", 5), ("dropper", 9), ("crafter", 9), ("furnace", 3),
                        ("brewing_stand", 5), ("decorated_pot", 1), ("jukebox", 1), ("chiseled_bookshelf", 6), ("oak_shelf", 3),
                        ("ender_chest", 0), ("campfire", 0), ("lectern", 0), ("stone", 0)):
        run(f"setblock {box} air")
        run(f"setblock {box} {block}")
        run(f"item replace block {box} container.{max(size - 1, 0)} with {'music_disc_13' if block == 'jukebox' else 'book'}")
        run(f"item replace block {box} container.{size} with stone")
        run(f"data get block {box}", ticks=2)
        run(f"item replace entity @s weapon from block {box} container.{max(size - 1, 0)}")
        run(f"item replace block {box} container.0 with stone 9")
        run(f"item override block {box} container.* with air")
    run(f"setblock {box} air")
    run(f"setblock {box} chest")
    run(f"item replace block {box} container.1 with stone 5")
    run(f"item replace block {box} container.3 with diamond_sword")
    run(f"item replace entity @s hotbar.* from block {box} container.*")
    run("data get entity @s Inventory")
    run(f"item fill entity @s hotbar.* from block {box} container.1")
    run(f"item replace block {box} container.8 from entity @s weapon {{type:set_count,count:3,add:true}}")
    run(f"item replace block {box} container.9 from entity @s weapon {{type:discard}}")
    run(f"item replace block {box} container.10 from block {box} container.27")
    run(f"item replace block {box} container.10 from block {ox} {oy} {oz + 9} contents")
    run(f"item replace block {ox} {oy} {oz + 9} contents from block {box} contents")
    run(f"item replace block {ox + 100000} {oy} {oz} contents with stone")
    run(f"item replace block {box} {{type:empty}} with stone")
    run(f"item replace block {box} contents from block {box} {{type:empty}}")
    # What a source means (the counts are the answer), and modifiers that draw nothing.
    ALL = '{type:slot_range,slots:"container.*"}'
    for k, source in enumerate((
            ALL, f"{{type:limit_slots,limit:4,slot_source:{ALL}}}", f"{{type:filtered,item_filter:{{items:stone}},slot_source:{ALL}}}",
            f"{{type:filtered,item_filter:{{count:0}},slot_source:{ALL}}}", f'[{{type:slot_range,slots:"container.3"}},{ALL}]',
            f'[{{type:slot_range,slots:"container.3"}},{{type:limit_slots,limit:3,slot_source:{ALL}}}]',
            '{type:slot_range,source:this,slots:"weapon"}', '{type:slot_range,source:attacker,slots:"weapon"}')):
        run(f"item fill block {box} {source} with dirt {k + 1}")
        run(f"item modify block {box} {source} {{type:set_count,count:{k + 2}}}")
        run(f"data get block {box} Items[{k}]")
        run(f"item fill block {box} container.{k + 10} with stone {k + 1}")
    MODIFIERS = (
        "{type:set_count,count:200}", "[{type:set_count,count:200},{type:set_count,count:-190,add:true}]", "{type:limit_count,limit:{max:3}}",
        "{type:set_item,item:diamond}", "{type:furnace_smelt}", "{type:furnace_smelt,use_input_count:false}", '{type:set_name,name:"x"}',
        '{type:set_name,name:"y",target:item_name}', "{type:set_damage,damage:0.25}", "{type:set_damage,damage:0.25,add:true}",
        "{type:set_enchantments,enchantments:{sharpness:3}}", "{type:set_enchantments,enchantments:{sharpness:3},add:true}",
        "{type:set_custom_data,tag:{a:1}}", '{type:set_custom_data,tag:"{b:{c:2}}"}', "{type:set_components,components:{damage:4}}",
        "{type:set_components,components:{max_stack_size:1}}", "{type:set_potion,id:swiftness}", '{type:set_lore,lore:["a","b"],mode:append}',
        '{type:set_lore,lore:["c"],mode:insert,offset:1}', '{type:set_lore,lore:["d"],mode:replace_section,offset:1,size:2}',
        "{type:toggle_tooltips,toggles:{damage:false}}", "{type:set_ominous_bottle_amplifier,amplifier:9}", "{type:explosion_decay}",
        "{type:set_count,count:9,condition:{type:killed_by_player}}", "{type:set_count,count:9,condition:{type:survives_explosion}}",
        "{type:filtered,item_filter:{items:stone},on_pass:{type:set_count,count:5},on_fail:{type:set_count,count:6}}", "{type:discard}")
    for modifier in MODIFIERS:
        for slot, stack in enumerate(("stone 10", "diamond_sword", "book 3", "potion")):
            run(f"item replace entity @s hotbar.{slot} with {stack}", ticks=1)
        run(f"item modify entity @s hotbar.* {modifier}")
        run("data get entity @s Inventory")
    # Into a stack: a box's places, a bundle's, which takes no more than a stack's worth.
    for k, (holder, component) in enumerate((("shulker_box[container=[{slot:1,item:{id:dirt}}]]", "container"),
                                             ("bundle[bundle_contents=[{id:dirt,count:60}]]", "bundle_contents"),
                                             ("bundle", "bundle_contents"), ("crossbow", "charged_projectiles"))):
        within = f'{{type:contents,component:{component},slot_source:{{type:slot_range,slots:"hotbar.{k}"}}}}'
        run(f"item replace entity @s hotbar.{k} with {holder}")
        for with_what in ("stone 8", "arrow 40", "air"):
            run(f"item replace entity @s {within} with {with_what}")
            run(f"data get entity @s Inventory[{{Slot:{k}b}}]")
        run(f"item fill entity @s {within} with arrow")
        run(f"item replace entity @s weapon.offhand from entity @s {within}")
        run(f"data get entity @s Inventory[{{Slot:{k}b}}]")
    # What an entity carries, wears, is.
    CARRIES = (("donkey", "Tame:1b", ("horse.0", "horse.chest", "saddle", "armor.body")), ("camel", "", ("horse.0", "horse.chest", "saddle")),
               ("llama", "Tame:1b,Strength:2,ChestedHorse:1b", ("horse.5", "horse.6", "armor.body")), ("horse", "Tame:1b", ("horse.0", "horse.chest", "armor.body")),
               ("piglin", "IsImmuneToZombification:1b", ("mob.inventory.7", "weapon")), ("pillager", "", ("mob.inventory.4", "mob.inventory.5")),
               ("villager", "", ("mob.inventory.7", "container.0")), ("allay", "", ("mob.inventory.0", "weapon")), ("cow", "", ("contents", "armor.head", "armor.chest")),
               ("armor_stand", "", ("weapon", "armor.head", "armor.body")), ("chest_minecart", "", ("container.26", "container.27", "weapon")),
               ("hopper_minecart", "", ("container.4", "container.5")), ("oak_chest_boat", "", ("container.26", "horse.0")),
               ("item", 'Item:{id:"minecraft:dirt",count:4},PickupDelay:32767s', ("contents", "container.1")), ("item_frame", "Facing:1b,Fixed:1b", ("contents", "weapon")),
               ("arrow", "NoGravity:1b,pickup:1b", ("contents", "weapon")), ("snowball", "NoGravity:1b", ("contents",)), ("fireball", "", ("contents",)))
    for kind, tag, slots in CARRIES:
        run(f'summon {kind} {frame} {{NoAI:1b,Tags:["it"]{"," + tag if tag else ""}}}')
        for slot in slots:
            for with_what in ("chest", "stone 7", "saddle", "air"):
                run(f"item replace entity @e[tag=it,type={kind}] {slot} with {with_what}")
            run(f"item replace entity @s weapon from entity @e[tag=it,type={kind}] {slot}")
        run(f"kill @e[tag=it,type={kind}]", ticks=22)
    run(f"setblock {box} air")
    run("clear @a")

    # ---- what is not a command, and who may run what
    section("permissions")
    run("nonsense")
    run("")
    run("list all of them")
    run("setblock ~ ~ ~2 stone", b)
    run("help", b)
    run("help setblock", b)
    run(f"op {name_b}")
    run(f"op {name_b}")                               # already one
    run("setblock ~ ~ ~4 stone", b)
    run("setblock ~ ~ ~4 air", b)
    run(f"deop {name_b}")
    run(f"deop {name_b}")
    run("setidletimeout 10")
    run("setidletimeout -1")
    run("setidletimeout 1", b)                        # not an operator's
    run("setidletimeout 0")                           # (vanilla writes it into its server.properties: put back)
    run("transfer example.invalid")
    run(f"transfer example.invalid 25566 {name_b}")
    run('transfer "a b" 1 @a')
    run("transfer example.invalid 0")
    run("transfer example.invalid 25565 Nobody")
    run("transfer example.invalid", b)
    run("kick Nobody")
    run(f"kick {name_b} that is enough")

    type_on_console(f"deop {name_a}")
    type_on_console("gamerule minecraft:spawn_mobs true")
    lock.close()
    a.c.close()
    Path(out_path).write_text(json.dumps({"origin": origin, "names": [name_a, name_b, name_c], "recorded": int(time.time() * 1000), "steps": steps}))
    print(f"wrote {out_path}")


# ----------------------------------------------------------------------------- the command tree

def _registry_names(registry: str) -> dict[int, str]:
    """The entries of a registry by id, from Mojang's registries report."""
    report = sorted((ROOT / ".cache" / "mc").glob("*/reports/registries.json"))
    if not report:
        sys.exit("command_probe: reports/registries.json is missing (mcgen.py reports)")
    entries = json.loads(report[-1].read_text())[registry]["entries"]
    return {e["protocol_id"]: name for name, e in entries.items()}


def parse_tree(r: mc.Reader) -> dict:
    """ClientboundCommandsPacket with every argument type of vanilla (the test client's
    parse_commands reads the ones this server names). The properties per type are those of the
    TYPE of each class of net.minecraft.commands.arguments (SerializableArgumentTypes), and who completes a node is
    a type of net.minecraft.commands.suggestions (SerializableSuggestionTypes)."""
    names = _registry_names("minecraft:command_argument_type")
    suggestions, contexts = _registry_names("minecraft:command_suggestion_type"), _registry_names("minecraft:context_key_set")
    nodes = []
    for _ in range(r.varint()):
        flags = r.u8()
        node = {"type": ("root", "literal", "argument")[flags & 3], "executable": bool(flags & 4),
                "restricted": bool(flags & 32), "child_ids": [r.varint() for _ in range(r.varint())]}
        if flags & 8:
            node["redirect_id"] = r.varint()
        if flags & 3:
            node["name"] = r.str()
        if flags & 3 == 2:
            parser = names[r.varint()]
            props = {}
            if parser in ("minecraft:float", "minecraft:double", "minecraft:integer", "minecraft:long", "minecraft:time"):
                bounds = r.u8()     # (MinMaxBounds.Bounds.createStreamCodec)
                read = {"float": r.f32, "double": r.f64, "integer": r.i32, "long": r.i64, "time": r.i32}[parser.split(":")[1]]
                if bounds & 1:
                    props["min"] = read()
                if bounds & 2:
                    props["max"] = read()
            elif parser == "minecraft:entity":
                mask = r.u8()
                props = {"amount": "single" if mask & 1 else "multiple", "type": "players" if mask & 2 else "entities"}
            elif parser == "minecraft:score_holder":
                props["amount"] = "multiple" if r.bool() else "single"
            elif parser in ("minecraft:vec2", "minecraft:vec3"):
                props["center"] = r.bool()
            elif parser == "minecraft:pattern":
                props = {"pattern": r.str(), "error": r.nbt() if r.bool() else None}
            elif parser in ("minecraft:resource_or_tag", "minecraft:resource", "minecraft:resource_selector"):
                props["registry"] = r.str()
            elif parser in ("minecraft:loot_table", "minecraft:loot_predicate", "minecraft:loot_modifier", "minecraft:slot_source",
                            "minecraft:context_int_provider", "minecraft:context_float_provider"):
                props["context"] = contexts[r.varint()]     # (ValidatableArgument.codecWithValidation)
            node["parser"], node["properties"] = parser, props
            if flags & 16:
                node["suggestions"] = suggestions[r.varint()]
                if node["suggestions"] == "minecraft:literal":
                    node["suggestions"] = ["literal", *(r.str() for _ in range(r.varint()))]
        nodes.append(node)
    root = nodes[r.varint()]
    r.done()
    for node in nodes:
        node["children"] = {nodes[i]["name"]: nodes[i] for i in node.pop("child_ids")}
        if "redirect_id" in node:
            node["redirect"] = nodes[node.pop("redirect_id")].get("name", "")   # "" is the root (execute run)
    return root


def _same_node(ours: dict, ref: dict, path: str, problems: list, extra: list) -> None:
    for key in ("type", "executable", "restricted", "parser", "properties", "suggestions", "redirect"):
        if ours.get(key) != ref.get(key):
            problems.append(f"{path}: {key} is {ours.get(key)!r}, vanilla's {ref.get(key)!r}")
    common = [n for n in ours["children"] if n in ref["children"]]
    if common != [n for n in ref["children"] if n in ours["children"]]:
        problems.append(f"{path}: children in the order {common}, vanilla's {[n for n in ref['children'] if n in ours['children']]}")
    for name, child in ours["children"].items():
        if name not in ref["children"]:
            problems.append(f"{path} {name}: not in vanilla's tree")
        else:
            _same_node(child, ref["children"][name], f"{path} {name}", problems, extra)
    extra.extend(f"{path} {name}" for name in ref["children"] if name not in ours["children"])


def compare_trees(ours: dict, ref: dict) -> tuple[list, list]:
    problems, extra = [], []
    for name, node in ours["children"].items():
        if name not in ref["children"]:
            problems.append(f"/{name}: vanilla has no such command")
        else:
            _same_node(node, ref["children"][name], "/" + name, problems, extra)
    return problems, extra


# ----------------------------------------------------------------------------- diff

def _text(v, bots: set):
    """A text component with the UUIDs that are random by nature replaced."""
    if isinstance(v, dict):
        out = {}
        for k, x in v.items():
            if k == "uuid" and isinstance(x, tuple) and len(x) == 4:
                hi, lo = (x[0] & 0xFFFFFFFF) << 32 | x[1] & 0xFFFFFFFF, (x[2] & 0xFFFFFFFF) << 32 | x[3] & 0xFFFFFFFF
                out[k] = x if f"{hi:016x}{lo:016x}" in bots else "<uuid>"
            elif k == "insertion" and isinstance(x, str) and UUID_RX.match(x) and x.replace("-", "") not in bots:
                out[k] = "<uuid>"
            else:
                out[k] = _text(x, bots)
        return out
    if isinstance(v, list):
        return [_text(x, bots) for x in v]
    return v


def _chat_type(r, bots: set) -> str:
    """ChatType.Bound: the type's id, the sender's name, the target's."""
    holder = r.varint()
    assert holder > 0, "a chat type spelled out in the packet"
    name = mc.snbt(_text(r.nbt(), bots))
    target = mc.snbt(_text(r.nbt(), bots)) if r.bool() else None
    return f"type {mc.load_registry('chat_type')[holder - 1]} name {name} target {target}"


def rec_time(st: dict, rec: dict) -> int:
    """About when a recording was made, in ms: a message's time is its server's, and "now"."""
    return rec.get("recorded", 0)


def _plain(v) -> str:
    """Enough of Component.getString to recognise a line: literal text and the children."""
    if isinstance(v, str):
        return v
    if isinstance(v, dict):
        return str(v.get("text", "")) + "".join(_plain(x) for x in v.get("extra", []))
    return ""


# Commands of which this server has some of the ways to write them: their line of `help` is another.
PARTLY = {"data",        # `data get` alone: no merge, modify, remove
          "execute"}     # `in` and `run` alone (docs/conventions/dimensions.md)

# What an entity saves, of the entries this server writes too (server/save/saved_tags.cpp) - but for
# those that are chance on vanilla (a mob is left-handed one time in twenty, its attributes come
# in the order of a map of objects, with a bonus drawn at random) or each server's own (the UUID
# of what was summoned).
ENTITY_KEYS = {"Pos", "Motion", "Rotation", "fall_distance", "Fire", "Air", "OnGround", "Invulnerable", "PortalCooldown",
               "Health", "HurtTime", "DeathTime", "AbsorptionAmount", "current_impulse_context_reset_grace_time", "FallFlying",
               "Brain", "CanPickUpLoot", "PersistenceRequired", "Age", "ForcedAge", "AgeLocked", "Invisible", "Small",
               "ShowArms", "DisabledSlots", "NoBasePlate", "Pose", "Inventory", "SelectedItemSlot", "abilities",
               "playerGameType", "Dimension", "SelectedItem", "equipment", "NoGravity"}


def _canonical(v) -> str:
    """A value with its maps in one order: what two servers mean that put the same map out differently."""
    if isinstance(v, dict):
        return "{" + ", ".join(f"{k!r}: {_canonical(v[k])}" for k in sorted(v, key=str)) + "}"
    if isinstance(v, (list, tuple)):
        return "[" + ", ".join(_canonical(x) for x in v) + "]"
    return repr(v)


def _elements(shown: str) -> list[str]:
    """The elements of a list as `/data get` shows it."""
    assert shown.startswith("[") and shown.endswith("]"), shown
    return [part.strip() for part in _split(shown[1:-1])]


def _entries(shown: str) -> dict[str, str]:
    """The entries of a compound as `/data get` shows it: "{a: 1b, b: [x, y], c: {d: "e, f"}}"."""
    assert shown.startswith("{") and shown.endswith("}"), shown
    out = {}
    for part in _split(shown[1:-1]):
        k, _, v = part.strip().partition(": ")
        out[k] = v
    return out


def _split(body: str) -> list[str]:
    depth, quote, start = 0, None, 0
    parts = []
    for i, ch in enumerate(body):
        if quote:
            if ch == quote and body[i - 1] != "\\":
                quote = None
        elif ch in "\"'":
            quote = ch
        elif ch in "{[":
            depth += 1
        elif ch in "}]":
            depth -= 1
        elif ch == "," and depth == 0:
            parts.append(body[start:i])
            start = i + 1
    if body[start:].strip():
        parts.append(body[start:])
    return parts


# ----------------------------------------------------------------------------- health and damage
#
# What the section "damage" compares of the packets a hit, a death and a return bring. None: not
# one of them - the row is made as in any other section.
_SOUNDS: dict[int, str] = {}


def _sound_names() -> dict[int, str]:
    """minecraft:sound_event by id, from the data generator's report (the cache a probe runs beside)."""
    if not _SOUNDS:
        report = json.loads(next((ROOT / ".cache" / "mc").glob("*/reports/registries.json")).read_text())
        _SOUNDS.update({v["protocol_id"]: k for k, v in report["minecraft:sound_event"]["entries"].items()})
    return _SOUNDS


# How high a jump goes a tick, from its first (LivingEntity.jumpFromGround, travelInAir: gravity, and a fiftieth less), as long as
# one lasts from thirty blocks up.
A_JUMP = [0.41999998688697815]
while len(A_JUMP) < 60:
    A_JUMP.append((A_JUMP[-1] - 0.08) * 0.9800000190734863)


def _damage_rows(name: str, hexdata: str, st: dict, whose, origin, bots: set):
    r = mc.Reader(bytes.fromhex(hexdata))
    rel = lambda pos, digits=3: tuple(round(v - o, digits) for v, o in zip(pos, origin))  # noqa: E731
    if name == "set_health":
        health, food, saturation = r.f32(), r.varint(), r.f32()
        # A peaceful world heals by the player's own clock - every twentieth of its ticks, whenever a
        # command came - and what is full heals of its saturation beside that: how the two fall
        # together is each run's own. That it is healed whole is what the step waits for.
        if "peaceful, and it does" in st["step"]:
            return [(name, "healed whole")] if health == 20.0 else [], []
        # How much saturation there is, where that is the script's doing: a peaceful world - the one
        # the other sections are played in - adds a point every twentieth tick a player has had.
        if st.get("section") != "food" or st["step"].startswith("B begins anew"):
            return [(name, f"health {health!r} food {food}")], []
        return [(name, f"health {health!r} food {food} saturation {saturation!r}")], []
    if name == "set_experience":
        progress, level, total = r.f32(), r.svarint(), r.svarint()
        # Orbs are taken one every other tick of the player's own, whichever touches it then: what it has when it
        # has them all is what the step waits for.
        if "(orbs)" in st["step"]:
            return [], []
        return [(name, f"progress {progress!r} total {total} level {level}")], []
    if name == "take_item_entity" and st.get("section") == "experience":
        return [], []       # (which orb is taken when - and whether one that died is still there to see it)
    if name in ("update_mob_effect", "remove_mob_effect"):
        eid, effect = r.varint(), EFFECT_NAMES[r.varint()]
        if name == "remove_mob_effect":
            return [(name, f"{whose(eid)}: {effect}")], []
        amplifier, duration, flags = r.varint(), r.svarint(), r.u8()
        # (Of an effect that came up from under another, how long it lasts yet is as long as the
        # player's server took over the one above it - loops, not ticks.)
        left = "<what is left>" if "over one that lasts" in st["step"] and not flags & 8 and amplifier == 0 else duration
        return [(name, f"{whose(eid)}: {effect} {amplifier} for {left} flags {flags}")], []
    if name == "damage_event":
        eid, kind = r.varint(), mc.load_registry("damage_type")[r.varint()]
        cause, direct = r.varint(), r.varint()
        at = rel((r.f64(), r.f64(), r.f64())) if r.bool() else None
        r.done()
        return [(name, f"{whose(eid)}: {kind} cause {whose(cause - 1) if cause else None} "
                       f"direct {whose(direct - 1) if direct else None} at {at}")], []
    if name == "hurt_animation":
        return [(name, f"{whose(r.varint())}: from {round(r.f32(), 3)}")], []
    if name == "player_combat_kill":
        return [(name, f"{whose(r.varint())}: {mc.snbt(_text(r.nbt(), bots))}")], []
    if name == "player_combat_enter":
        return [(name, "")], []
    if name == "player_combat_end":
        return [(name, "(how long is not compared)")], []
    if name == "respawn":
        # CommonPlayerSpawnInfo, then what is kept.
        kind, dimension = r.varint(), r.str()
        mode, before, flat = r.varint(), r.varint() - 1, r.bool()
        died = (r.str(), rel(mc.unpack_block_pos(r.u64()))) if r.bool() else None
        cooldown, sea, kept = r.varint(), r.varint(), r.u8()
        r.done()
        return [(name, f"dimension type {kind} {dimension} mode {mode} before {before} flat {flat} died at {died} "
                       f"portal {cooldown} sea {sea} kept {kept}")], []
    if name == "add_entity_motion":     # ...and what a blast throws whom it is told by
        return [(name, f"{whose(r.varint())}: {tuple(round(v, 4) for v in mc.read_lp_vec3(r))}")], []
    if name == "set_entity_motion":
        # A player's, which a hit sends (Entity.markHurt) and a blow changes. A mob's is how it
        # falls and what it is pushed by, and an item's how it was thrown: physics_probe.py's.
        eid = r.varint()
        if whose(eid) == "another's":
            return [], []
        speed = mc.read_lp_vec3(r)
        # (Who left the ground with its last packet but one has jumped, as far as a server knows, and its body has travelled on in
        # every loop since: how many those were between two packets is not a probe's to say.)
        if speed[0] == speed[2] == 0 and any(abs(speed[1] - v) < 2e-4 for v in A_JUMP):
            return [(name, f"{whose(eid)}: up or down, as a jump goes")], []
        return [(name, f"{whose(eid)}: {tuple(round(v, 4) for v in speed)}")], []
    if name == "entity_event":
        eid, event = r.i32(), r.u8()
        return None if 24 <= event <= 28 else ([(name, f"{whose(eid)}: {event}")], [])
    if name == "set_entity_data":
        eid = r.varint()
        data = mc.read_entity_data(r)
        shown = {mc.DATA["kPose"]: "pose", mc.DATA["kHealth"]: "health", mc.DATA["kAirSupply"]: "air"}
        if st.get("section") == "sleep" and mc.DATA["kSleepingPos"] in data:
            bed = data[mc.DATA["kSleepingPos"]][1]
            data[mc.DATA["kSleepingPos"]] = (0, bed and rel(bed, 0))
            shown[mc.DATA["kSleepingPos"]] = "sleeps at"
        if st.get("section") == "effect":
            # What its effects show: whether it is seen and glows (the two flags of the eight),
            # the particles - one a visible effect, in the order of a map of the JVM's: sorted - and
            # whether they are all ambient; a player's hits in store.
            shown.update({mc.DATA["kEffectParticles"]: "particles", mc.DATA["kEffectAmbience"]: "ambience"})
            if whose(eid) != "another's":
                shown[mc.DATA["kPlayerAbsorption"]] = "absorption"
            if mc.DATA["kSharedFlags"] in data:
                data[mc.DATA["kSharedFlags"]] = (0, data[mc.DATA["kSharedFlags"]][1] & 0x60)
                shown[mc.DATA["kSharedFlags"]] = "unseen 32, glowing 64:"
            if mc.DATA["kEffectParticles"] in data:
                data[mc.DATA["kEffectParticles"]] = (0, sorted(data[mc.DATA["kEffectParticles"]][1], key=str))
        # (A mob as it appears: vanilla says how healthy it is, ours where that is not its kind's.)
        fresh = whose(eid) == "another's" and st["step"].lstrip("/").split(" ")[0] in ("summon", "tp")
        if "peaceful, and it does" in st["step"]:     # (the health on the way to whole: see set_health)
            shown.pop(mc.DATA["kHealth"])
        return [(name, f"{whose(eid)}: {shown[k]} {data[k][1]!r}") for k in sorted(data) if k in shown and not fresh], []
    if name == "remove_entities":   # (in the order of a set, where they are several: at the end of the step, sorted)
        gone = [("~" + name, f"{whose(r.varint())}") for _ in range(r.varint())]
        # (An orb goes when it is taken, or - for one that died - with everything else it saw: when is drawn.)
        return [], [row for row in gone if not ("(orbs)" in st["step"] and row[1] == "another's")]
    if name == "sound":
        holder = r.varint()
        if holder == 0:
            return None
        sound = _sound_names()[holder - 1]
        if not any(word in sound for word in ("hurt", "death", "fall", "break", "burn")):
            return [], []       # a sound of the world (footsteps, an item picked up), not of a hit
        source = r.varint()
        pos = rel((r.i32() / 8, r.i32() / 8, r.i32() / 8))
        return [(name, f"{sound} source {source} at {pos} volume {r.f32()} pitch {'<drawn>' if 'player' not in sound else r.f32()}")], []
    if name == "add_entity":
        eid = r.varint()
        r.take(16)
        etype = r.varint()
        kind = next(k for k, v in mc.ENTITY_TYPE.items() if v == etype)
        if kind == "kItem":     # what the dead leave: how it is thrown is drawn
            return [], [(name, "an item")]
        if kind == "kExperienceOrb" and "(orbs)" in st["step"]:     # ...and so is how its orbs hop
            return [], [(name, "an orb")]
        if kind == "kPlayer":   # (where: vanilla shows it where it was last told to be, and moves it then)
            return [], [(name, whose(eid))]
        return [], [(name, f"{kind} at {rel((r.f64(), r.f64(), r.f64()))}")]
    if name == "player_position" and "asks to come back" in st["step"]:
        if st.get("section") in ("sleep", "spawn"):    # ...to a place of its own, where it has one - or the world's, moved near
            r.varint()
            pos = rel((r.f64(), r.f64(), r.f64()))
            r.take(24)
            rot = (round(r.f32(), 3), round(r.f32(), 3))
            return [(name, f"comes back at {pos} rot {rot}" if max(abs(v) for v in pos) < 64 else "comes back at the world's spawn")], []
        return [("  (not compared)", "where it comes back: vanilla picks a spot around the world's spawn")], []
    if st.get("section") == "sleep":
        if name == "animate":
            eid, action = r.varint(), r.u8()
            return [(name, f"{whose(eid)}: {action}")], []
        if name == "player_position":
            r.varint()
            pos = rel((r.f64(), r.f64(), r.f64()))
            r.take(24)
            return [(name, f"at {pos} rot {(round(r.f32(), 3), round(r.f32(), 3))} relative {r.i32():#x}")], []
    if name in ("game_event", "player_abilities"):
        return [(name, f"{r.u8()} with {r.f32()}" if name == "game_event" else f"flags {r.u8()}")], []
    if name == "ticking_step":      # (what keeps the servers in step takes some of these for its own: pace.py)
        return [], []
    if name == "player_info_update":
        return [], []
    return None


_ITEM_NAMES: dict[int, str] = {}


def _stack(stack) -> str:
    if stack is None:
        return "nothing"
    if not _ITEM_NAMES:
        _ITEM_NAMES.update({v: k for k, v in mc.ITEM.items()})
    item, count, components = stack
    return f"{_ITEM_NAMES.get(item, item)} x{count}" + (f" {_canonical(components)}" if components else "")


def _nether_spot(origin) -> tuple:
    """Where the section dimension goes in the nether: under the spot, as the nether is to the overworld (an eighth),
    so that coming back by "~" is coming back near it - and not seven thousand blocks off, which is an advancement
    with experience in it on a vanilla server (nether/fast_travel). Over the nether's roof of bedrock: in the air on
    both servers (a vanilla server sets the pose of a player that is in a block)."""
    return (origin[0] // 8, 131, origin[2] // 8)


def _bed_places(origin) -> tuple:
    """Where the section bed_rule sets its beds, the foot of each: in the nether high over its roof, and in the end out
    where nothing is - past the dragon's reach (EndDragonFight's players are within 192 blocks of the middle), short of
    the islands (beyond a thousand) - so that no blast finds anything it could break or put fire on."""
    nx, _, nz = _nether_spot(origin)
    return (nx + 60, 150, nz + 40), (300 + origin[0] // 32 % 400, 100, 300 + origin[2] // 32 % 400)


def _bed_rule_rows(name: str, hexdata: str, st: dict, origin, blocks: dict):
    """Section bed_rule: the blocks about the beds, by where they are from the bed's foot (into `blocks`, the step's:
    a /fill takes two chunks, whose packets come in either order); the blast, but for how many blocks its rays reached
    (each a strength drawn); a block's event. None: the section dimension's way."""
    r = mc.Reader(bytes.fromhex(hexdata))
    places = _bed_places(origin)

    def rel(pos) -> tuple | None:
        for place in places:
            if max(abs(p - o) for p, o in zip(pos, place)) <= 16:
                return tuple(round(p - o, 6) for p, o in zip(pos, place))
        return None
    if name in ("block_update", "section_blocks_update"):
        changed = dict([mc.parse_block_update(r)]) if name == "block_update" else mc.parse_section_blocks_update(r)
        near = {at: state for pos, state in changed.items() if (at := rel(pos)) is not None}
        # (Under where B stands, by itself, in a step that sets nothing: the block under a player, sent again - see
        # _dimension_rows.)
        if name == "block_update" and set(near) == {(0, -1, -4)} and not st["step"].startswith(("B: /fill", "B: /setblock")):
            return [("  (not compared)", "the blocks under a player, sent again")], []
        blocks.update(near)
        return [], []
    if name == "explode":
        e = mc.read_explosion(r)
        return [(name, f"at {rel(e['center'])} radius {e['radius']} particle {e['particle']} sound {e['sound']} "
                       f"block particles {e['block_particles']} (how many blocks it reached: drawn)")], []
    if name == "add_entity_motion":     # (what a blast throws whom it is told by)
        return [(name, f"by {(r.varint(), tuple(round(v, 4) for v in mc.read_lp_vec3(r)))[1]}")], []
    if name == "level_event":       # (elsewhere: what the terrain of vanilla's nether does by itself)
        kind, at = r.i32(), rel(mc.unpack_block_pos(r.u64()))
        return ([(name, f"{kind} at {at} data {r.i32()} global {r.bool()}")] if at is not None else []), []
    return None


# Section dimension: what this server refuses in words of its own where a vanilla server runs the line - of the
# commands none any more (docs/conventions/dimensions.md, "Where this differs from vanilla"). Recorded on both; the answers are not compared.
OWN_WORDS: set = set()


def _shown_once(packets: list) -> list:
    """Section dimension: an entity that was shown, taken away and shown again within one step is taken as shown.
    Two players who come together into chunks that are not loaded are shown to each other at once
    (ChunkMap.addEntity), and are taken away again if a movement of either - its answer to the teleport is one - is
    read while the chunk they stand in waits to be sent (ChunkMap.move: isChunkTracked), to be shown anew behind
    it. Whether that happens is a matter of when the chunk is ready, on a vanilla server as on this one: here the
    chunks of an empty nether are there a loop later, with the answer; a vanilla server makes its terrain for
    longer. The row that stands for the second showing is not compared."""
    def entity(hexdata: str) -> int:
        return mc.Reader(bytes.fromhex(hexdata)).varint()

    pairing = ("set_entity_data", "update_attributes", "set_equipment", "rotate_head", "entity_position_sync")
    out, shown, i = [], set(), 0
    while i < len(packets):
        name, hexdata = packets[i]
        if name == "add_entity":
            shown.add(entity(hexdata))
        elif name == "remove_entities":
            r = mc.Reader(bytes.fromhex(hexdata))
            ids = [r.varint() for _ in range(r.varint())]
            again = next((j for j in range(i + 1, len(packets))
                          if packets[j][0] == "add_entity" and [entity(packets[j][1])] == ids), None)
            if len(ids) == 1 and ids[0] in shown and again is not None:
                end = again + 1
                while end < len(packets) and packets[end][0] in pairing and entity(packets[end][1]) == ids[0]:
                    end += 1
                out.extend(packets[i + 1:again])
                out.append(("(shown again)", ""))
                i = end
                continue
        out.append(packets[i])
        i += 1
    return out


def _dimension_rows(name: str, hexdata: str, st: dict, bots: set, origin):
    """Section dimension: every packet of a change of dimension in its order, places as they are (the probe names
    each in full, the same on both servers). None: the other sections' way (_damage_rows, then _normalise's)."""
    r = mc.Reader(bytes.fromhex(hexdata))
    nether_spot = nx, ny, nz = _nether_spot(origin)
    set_there = {(nx + 12, ny - 1, nz), (nx, ny + 9, nz)}     # (what /setblock does there)
    if name == "system_chat" and st["step"] in OWN_WORDS:
        return [("  (not compared)", "a vanilla server's answer, and this server's refusal in its own words")], []
    if name == "respawn":
        kind, dimension = r.varint(), r.str()
        mode, before, flat = r.varint(), r.varint() - 1, r.bool()
        died = (r.str(), mc.unpack_block_pos(r.u64())) if r.bool() else None
        cooldown, sea, kept = r.varint(), r.varint(), r.u8()
        r.done()
        return [(name, f"dimension type {kind} {dimension} mode {mode} before {before} flat {flat} died at {died} "
                       f"portal {cooldown} sea {sea} kept {kept}")], []
    if name == "change_difficulty":
        return [(name, f"{r.varint()} locked {r.bool()}")], []
    if name == "commands":
        return [(name, "(the tree: compared with the one of `joined`)")], []
    if name == "player_position":
        tid = r.varint()
        pos, delta = (r.f64(), r.f64(), r.f64()), (r.f64(), r.f64(), r.f64())
        rot, flags = (r.f32(), r.f32()), r.i32()
        if "presses respawn" in st["step"] and max(abs(v) for v in pos) > 30_000:
            pos = "(far from the spot)"
        return [(name, f"pos {pos} delta {delta} rot {rot} relative {flags:#x}")], []
    if name == "set_chunk_cache_center":
        return [(name, f"{(r.svarint(), r.svarint())}")], []
    if name == "forget_level_chunk":    # (counted where they come in a row: _normalise)
        return [(name, "1 chunk")], []
    if name == "player_abilities":
        return [(name, f"flags {r.u8()} flying at {round(r.f32(), 4)} walking at {round(r.f32(), 4)}")], []
    if name == "set_time":
        r.i64()     # the game time: each server's own
        names = mc.load_registry("world_clock")
        clocks = []
        for _ in range(r.varint()):
            clock = r.varint()
            _ticks, partial, rate = r.varlong(), r.f32(), r.f32()
            clocks.append(f"{names[clock]} (its ticks its own) + {partial} at rate {rate}")
        r.done()
        if not clocks:      # the beat of every twentieth tick: falls where it falls
            return [("  (not compared)", "the game time")], []
        return [(name, "; ".join(sorted(clocks)))], []
    if name in ("block_update", "section_blocks_update"):
        # Near the spot: what a command did. Elsewhere: the terrain of vanilla's nether and end, which ours has not -
        # what flows and burns there as it is made.
        changed = dict([mc.parse_block_update(r)]) if name == "block_update" else mc.parse_section_blocks_update(r)
        # ...and a block by itself in a step that sets none: the blocks under a player, which are sent again when a
        # client says it stands on the ground and the server's player was not seen to land there
        # (forceSendPlayerSupportBlocks: "standing on air - force-sending blocks below", once in 200 ticks a
        # connection - and each server has had ticks of its own: in which step is chance).
        if name == "block_update" and not st["step"].startswith("/setblock"):
            return [("  (not compared)", "the blocks under a player, sent again")], []
        near = {tuple(p - o for p, o in zip(pos, origin)): state for pos, state in changed.items()
                if max(abs(p - o) for p, o in zip(pos, origin)) < 64 or pos in set_there}
        return ([("blocks", str(sorted(near.items())))] if near else []) + \
            ([("  (not compared)", "the terrain's own blocks")] if len(near) < len(changed) else []), []
    if name == "game_event":
        return [(name, f"{r.u8()} with {r.f32()!r}")], []
    if name == "ticking_step":
        return [(name, f"{r.varint()} steps")], []
    if name == "container_set_content":
        container, _state = r.varint(), r.varint()
        items = [mc.read_item(r) for _ in range(r.varint())]
        carried = mc.read_item(r)
        held = ", ".join(f"{i}: {_stack(s)}" for i, s in enumerate(items) if s is not None)
        return [(name, f"container {container}, {len(items)} slots, {held or 'all empty'}; cursor {_stack(carried)}")], []
    if name == "container_set_slot":
        container, _state, slot = r.varint(), r.varint(), r.i16()
        return [(name, f"container {container} slot {slot} {_stack(mc.read_item(r))}")], []
    if name == "set_player_inventory":
        return [(name, f"slot {r.varint()} {_stack(mc.read_item(r))}")], []
    if name == "set_cursor_item":
        return [(name, _stack(mc.read_item(r)))], []
    if name == "set_held_slot":
        return [(name, f"slot {r.varint()}")], []
    if name == "open_screen":
        window = r.varint()
        return [(name, f"window {window} menu {r.varint()} title {mc.snbt(r.nbt())}")], []
    if name == "sound":
        holder = r.varint()
        sound = _sound_names()[holder - 1] if holder else r.str()
        if not holder and r.bool():
            r.f32()
        source = r.varint()
        pos = (r.i32() / 8, r.i32() / 8, r.i32() / 8)
        volume, pitch = r.f32(), r.f32()
        drawn = "chest" in sound or "player" not in sound      # (a lid's pitch is drawn: ChestBlockEntity.playSound)
        return [(name, f"{sound} source {source} at {pos} volume {volume} pitch {'<drawn>' if drawn else pitch}")], []
    if name == "player_look_at":
        anchor, pos = r.varint(), (r.f64(), r.f64(), r.f64())
        to = f" of an entity, its anchor {(r.varint(), r.varint())[1]}" if r.bool() else ""
        return [(name, f"from {anchor} at {pos}{to}")], []
    if name in ("player_info_update", "player_info_remove"):
        if name == "player_info_remove":
            return [(name, ", ".join("a bot" if r.uuid() in bots else "another" for _ in range(r.varint())))], []
        actions = r.u8()
        count = r.varint()
        if actions == 0x10:     # UPDATE_LATENCY alone: every 600 loops (ServerCommonPacketListenerImpl's keep-alive), where it falls
            return [("  (not compared)", "latencies")], []
        return [(name, f"actions {actions:#x} of {count}")], []
    return None


def _normalise(rec: dict, who: str, commands: set | None) -> tuple[dict[str, list], dict]:
    origin = rec["origin"]
    bots = {mc.offline_uuid(n) for n in rec["names"]}
    out, tree = {}, None
    own_id = None
    bot_ids = {}    # the bots this one was shown, by entity id
    letters = {mc.offline_uuid(n): "ABC"[i] for i, n in enumerate(rec["names"][:3])}

    def whose(eid: int) -> str:
        return "its own" if eid == own_id else bot_ids.get(eid, "another's")

    counted = [0]   # the game time when it was last asked for (the part about /tick)
    bars = {}       # the boss bars it was shown, by their UUIDs - drawn where they are made - in the order they came
    for st in rec["steps"]:
        rows, appeared = [], []
        blocks = {}
        if who == "C":      # (a third bot is there for one step, and is another one every time: so is its id)
            own_id = None
        crossing = st.get("section") in ("dimension", "bed_rule", "bossbar")
        for name, hexdata in (_shown_once(st.get(who, [])) if crossing else st.get(who, [])):
            if name == "(shown again)":
                rows.append(("  (not compared)", "an entity taken away and shown again as the chunk it stands in came"))
                continue
            r = mc.Reader(bytes.fromhex(hexdata))
            if name == "add_entity":
                eid, uuid = r.varint(), r.uuid()
                if uuid in letters:
                    bot_ids[eid] = letters[uuid] + "'s"
                r = mc.Reader(bytes.fromhex(hexdata))
            if st.get("section") == "bed_rule" and (made := _bed_rule_rows(name, hexdata, st, origin, blocks)) is not None:
                rows.extend(made[0])
                continue
            # (Not this section's: who joins, in the tab list; and the ticks the probe asks for itself - in which step one is said is chance.)
            if st.get("section") == "bossbar" and name in ("player_info_update", "ticking_step"):
                continue
            if crossing and (made := _dimension_rows(name, hexdata, st, bots, origin)) is not None:
                if name == "forget_level_chunk" and rows and rows[-1][0] == name:
                    rows[-1] = (name, f"{int(rows[-1][1].split()[0]) + 1} chunks")
                    continue
                rows.extend(made[0])
                appeared.extend(made[1])
                continue
            # Who stands where one comes back is shown to it when the chunk they stand in has gone out and - on a
            # vanilla server - its client has moved since (ChunkMap.move: the probe says so when all its chunks have
            # come), here with the tracker's next look at it. Before or behind the word of its own attributes, which
            # the same tick has, is each server's own: like the other packets of who appears, at the end of the step.
            if st.get("section") == "dimension" and name == "set_entity_data" and "presses respawn" in st["step"] and \
                    whose(mc.Reader(bytes.fromhex(hexdata)).varint()) != "its own":
                appeared.extend(_damage_rows(name, hexdata, st, whose, origin, bots)[0])
                continue
            if st.get("section") in ("damage", "death", "sleep", "spawn", "food", "effect", "experience", "dimension", "bed_rule", "bossbar") and \
                    (made := _damage_rows(name, hexdata, st, whose, origin, bots)) is not None:
                for row in made[0]:     # (a hit's set_entity_motion comes twice from vanilla: once is enough)
                    if not (row[0] == "set_entity_motion" and rows and rows[-1] == row):
                        rows.append(row)
                    # (Effects that go together go in the order of a map of the JVM's: sorted.)
                    at = len(rows) - 1
                    while row[0] == "remove_mob_effect" and at > 0 and rows[at - 1][0] == row[0] and rows[at - 1][1] > rows[at][1]:
                        rows[at - 1], rows[at] = rows[at], rows[at - 1]
                        at -= 1
                appeared.extend(made[1])
                continue
            if st.get("section") == "glide" and name in ("set_entity_data", "set_entity_motion", "block_update", "section_blocks_update"):
                # Its flags and its pose, to itself and to who sees it, and that this one is told how fast it goes: how fast that is,
                # and how often it is said in a step, goes by the loops each server has had - like when the blocks under who says
                # that it stands are told again (forceSendPlayerSupportBlocks), which is no row.
                if name in ("set_entity_data", "set_entity_motion"):
                    eid = r.varint()
                    data = mc.read_entity_data(r) if name == "set_entity_data" else {}
                    made = [(name, f"{whose(eid)} {what} {data[mc.DATA[key]][1]}")
                            for key, what in (("kSharedFlags", "flags"), ("kPose", "pose")) if mc.DATA[key] in data]
                    told = ("set_entity_motion", f"how fast {whose(eid)} goes")
                    if name == "set_entity_motion" and told not in rows:
                        made = [told]
                    # (Whether it was said once more before the glide ended goes by whether a loop passed before the server read that.)
                    if (name, f"{whose(eid)} flags 0") in made and told in rows:
                        rows.remove(told)
                    rows.extend(made)
                continue
            if name == "boss_event":
                bar, op = bars.setdefault(r.uuid(), len(bars) + 1), r.varint()
                said = [mc.BAR_OPERATIONS[op]]
                if op in (0, 3):
                    said.append(mc.snbt(_text(r.nbt(), bots)))
                if op in (0, 2):
                    said.append(f"at {r.f32()!r}")
                if op in (0, 4):
                    said += [mc.BAR_COLORS[r.varint()], mc.BAR_OVERLAYS[r.varint()]]
                if op in (0, 5):
                    said.append(f"flags {r.u8()}")
                r.done()
                rows.append((name, f"bar {bar}: " + " ".join(said)))
                continue
            if name == "player_chat":
                # The count of player_chat packets this client was sent (compared: both servers
                # count from 0), the sender, and a message without a session: index 0, no
                # signature, the server's own time, salt 0, nothing seen.
                count, sender, index = r.varint(), r.uuid(), r.varint()
                signature = r.take(256).hex() if r.bool() else None
                content, stamp, salt = r.str(), r.i64(), r.i64()
                seen = [r.take(256).hex() if (packed := r.varint()) == 0 else packed - 1 for _ in range(r.varint())]
                unsigned = _text(r.nbt(), bots) if r.bool() else None
                mask = r.varint()
                rows.append((name, f"#{count} from {sender} index {index} signature {signature} {content!r} "
                                   f"time {'now' if abs(stamp - rec_time(st, rec)) < 600_000 else stamp} salt {salt} seen {seen} "
                                   f"unsigned {mc.snbt(unsigned) if unsigned is not None else None} mask {mask} {_chat_type(r, bots)}"))
                r.done()
            elif name == "disguised_chat":
                rows.append((name, f"{mc.snbt(_text(r.nbt(), bots))} {_chat_type(r, bots)}"))
                r.done()
            elif name == "set_time":
                # The game time is each server's own. The beat of every twentieth tick names no
                # clock and falls where it falls; a clock that is named is compared in full, in
                # the order of its id (the map is a hash map's).
                r.i64()
                clocks = {}
                for _ in range(r.varint()):
                    clock = r.varint()
                    clocks[clock] = (r.varlong(), r.f32(), r.f32())
                r.done()
                if clocks:
                    # Where a clock that runs has come to is its world's own: the end's, always;
                    # the overworld's until it is stopped, and for whoever joins before that.
                    names = mc.load_registry("world_clock")
                    running = st["step"] in ("/time pause", "C joins, says something and leaves", "W comes into the rain and leaves") or \
                        "asks to come back" in st["step"]
                    rows.append((name, " ".join(
                        f"{names[c]}: {'its own' if running or names[c] != 'minecraft:overworld' else t} ticks + {p} at rate {rate}"
                        for c, (t, p, rate) in sorted(clocks.items()))))
                else:
                    rows.append(("  (not compared)", "the game time"))
            elif name == "ticking_state":
                # (The rate to a tenth: its thousandths are the probe's marks - pace.py.)
                rows.append((name, f"rate {round(r.f32(), 1)} frozen {r.bool()}"))
            elif name == "ticking_step":
                rows.append((name, f"{r.varint()} steps"))
            elif name == "command_suggestions":
                asked, start, length = r.varint(), r.varint(), r.varint()
                texts = []
                for _ in range(r.varint()):
                    texts.append(r.str() + (" (" + mc.snbt(r.nbt()) + ")" if r.bool() else ""))
                r.done()
                rows.append((name, f"#{asked} {start}+{length}: {texts}"))
            elif name == "system_chat":
                value = _text(r.nbt(), bots)
                overlay = r.bool()
                line = _plain(value)
                key = value.get("translate", "") if isinstance(value, dict) else ""
                if key.startswith("chat.type.advancement"):
                    rows.append(("  (not compared)", key))
                    continue
                if key == "commands.bossbar.get.players.some":
                    # (Who has the bar is a HashSet of players, whose hash is their entity id: each server's own.)
                    names = value["with"][2].get("extra", []) if isinstance(value["with"][2], dict) else []
                    if len(names) > 1:
                        value["with"][2]["extra"] = sorted((n for n in names if _plain(n) != ", "), key=_plain)
                if st["step"].endswith("/help") or st["step"].endswith("B: /help"):   # one line per command: only those both have
                    if commands is not None and line.split(" ")[0].lstrip("/") not in commands - PARTLY:
                        continue
                if key == "commands.time.query.gametime" and st.get("section") == "tick":
                    # Counted from when it was last asked: so many ticks a step or a sprint took.
                    now = int(value["with"][0])
                    since, counted[0] = now - counted[0], now
                    rows.append((name, key + (f" +{since} since it was last asked" if st["step"].startswith("/") else " (to count from)")))
                    continue
                if key.startswith("commands.tick.query."):   # how long a tick takes is each server's own
                    args = value["with"]
                    shown = {"commands.tick.query.rate.running": f"rate {args[0]}, target {args[-1]}",
                             "commands.tick.query.rate.sprinting": f"rate {args[0]}"}.get(key, f"of {args[-1]} samples")
                    rows.append((name, f"{key} {shown} (the times are each server's own)"))
                    continue
                if key == "chat.type.admin" and isinstance(value["with"][1], dict) and \
                        value["with"][1].get("translate") == "commands.tick.sprint.report":
                    rows.append((name, f"{key} {_plain(value['with'][0])} commands.tick.sprint.report (how fast is each server's own)"))
                    continue
                if key == "commands.tick.sprint.report":    # (26.4: who ends a sprint is told by itself)
                    rows.append((name, f"{key} (how fast is each server's own)"))
                    continue
                if key == "commands.attribute.modifier.value.get.success" and value["with"][0] == "minecraft:random_spawn_bonus":
                    # What Mob.finalizeSpawn drew for this mob: each server's own (here it is made of the mob's UUID).
                    rows.append((name, f"{key} {value['with'][0]} of {mc.snbt(value['with'][1])}: <drawn>"))
                    continue
                if key == "commands.seed.success":
                    # The seed is each world's own; how it is said - in brackets, green, copied by a click - is compared.
                    seed = value["with"][0]["with"][0]["text"]
                    assert re.fullmatch(r"-?\d+", seed), seed
                    rows.append((name, mc.snbt(value).replace(seed, "<the seed>") + f" overlay {overlay}"))
                    continue
                if key == "commands.time.query.gametime" or (key == "commands.time.query.absolute" and "the_end" in line):
                    rows.append((name, key + " (a count of ticks: each server's own)"))
                    continue
                failed = value["extra"][0] if isinstance(value, dict) and value.get("color") == "red" and value.get("extra") else None
                if isinstance(failed, dict) and failed.get("translate") == "argument.component.invalid":
                    # Why it is none: DataFixerUpper's words on vanilla, this server's on ours.
                    rows.append((name, "argument.component.invalid (the reason is each server's own)"))
                    continue
                if isinstance(failed, dict) and failed.get("translate") == "arguments.item.component.malformed":
                    rows.append((name, f"arguments.item.component.malformed {failed['with'][0]} (the reason is each server's own)"))
                    continue
                if key == "commands.data.entity.query" and st["step"].endswith(" attributes"):
                    # A map of objects by where the JVM put them, saved in that order: compared as a set.
                    # (What a mob draws for itself when it is made - Mob.finalizeSpawn - is its own.)
                    shown = re.sub(r'(id: "minecraft:random_spawn_bonus", amount: )[-0-9.eE]+d', r"\1<drawn>", _plain(value["with"][-1]))
                    rows.append((name, key + " " + ", ".join(sorted(_elements(shown)))))
                    continue
                if key == "commands.data.entity.query" and re.fullmatch(r"/data get entity \S+", st["step"]):
                    # An entity as a whole: the entries this server writes are compared, the others listed.
                    # (What a player carries depends on which of the dropped items flew its way.)
                    compared = ENTITY_KEYS - ({"Inventory"} if st["step"].endswith(" @s") else set())
                    entries = _entries(_plain(value["with"][-1]))
                    rows.append((name, key + " " + ", ".join(f"{k}: {v}" for k, v in sorted(entries.items()) if k in compared)))
                    rows.append(("  (not compared)", "entries " + " ".join(sorted(k for k in entries if k not in compared))))
                    continue
                rows.append((name, mc.snbt(value) + (" (overlay)" if overlay else "")))
            elif name == "disconnect":
                rows.append((name, mc.snbt(_text(r.nbt(), bots))))
            elif name in ("block_update", "section_blocks_update"):
                changed = dict([mc.parse_block_update(r)]) if name == "block_update" else mc.parse_section_blocks_update(r)
                for pos, state in changed.items():
                    rel = tuple(p - o for p, o in zip(pos, origin))
                    # The ground: a random tick's doing. (C stands where it joined, on ground of another height.)
                    if (rel[1] == -1 or who == "C") and state in (mc.BLOCK["kDirt"], mc.BLOCK["kGrassBlock"]):
                        rows.append(("  (not compared)", f"grass and dirt at {rel}"))
                    else:
                        blocks[rel] = state
            elif name == "player_position":
                r.varint()
                pos, delta = (r.f64(), r.f64(), r.f64()), (r.f64(), r.f64(), r.f64())
                rot, flags = (r.f32(), r.f32()), r.i32()
                if who == "C":      # where one joins: vanilla picks a spot around the world's spawn, ours the spawn
                    rows.append(("  (not compared)", f"C joins at {pos}"))
                    continue
                rows.append((name, f"pos {pos} delta {delta} rot {rot} relative {flags:#x}"))
            elif name == "set_default_spawn_position":
                # Where the world begins is each world's own, until /setworldspawn puts it near the spot
                # (section spawn); the way one faces there is compared everywhere.
                dimension, pos, yaw, pitch = r.str(), mc.unpack_block_pos(r.u64()), r.f32(), r.f32()
                r.done()
                rel = tuple(p - o for p, o in zip(pos, origin))
                rows.append((name, f"{dimension} {rel if max(abs(v) for v in rel) < 64 else 'the world its own'} yaw {yaw} pitch {pitch}"))
            elif name == "player_look_at":
                anchor, pos = r.varint(), tuple(v - o for v, o in zip((r.f64(), r.f64(), r.f64()), origin))
                # (Which entity is an id of each server's own.)
                to = f" of an entity, its anchor {(r.varint(), r.varint())[1]}" if r.bool() else ""
                rows.append((name, f"from {anchor} at {pos}{to}"))
            elif name == "sound":
                holder = r.varint()
                if holder != 0:
                    if holder - 1 in SIGN_SOUNDS:
                        sound, pitch_free = SIGN_SOUNDS[holder - 1], False
                    elif st.get("section") == "eggs":
                        # Mob.playAmbientSound as an egg's mob appears: a draw of pitch
                        # (compared in mob_probe.py, part eggs).
                        rows.append(("  (not compared)", f"sound {holder - 1}: what a mob says as it appears"))
                        continue
                    elif holder - 1 != mc.SOUND["kEntityItemPickup"]:
                        continue     # a sound of the world (footsteps, a block placed), not of a command
                    else:
                        sound, pitch_free = "entity.item.pickup", True
                else:
                    sound, pitch_free = r.str(), False
                    assert not r.bool()
                source = r.varint()
                pos = tuple(v / 8 - o for v, o in zip((r.i32(), r.i32(), r.i32()), origin))
                volume, pitch = r.f32(), r.f32()
                rows.append((name, f"{sound} source {source} at {pos} volume {volume} pitch {'random' if pitch_free else pitch}"))
            elif name == "open_screen":
                r.varint()
                rows.append((name, f"menu {r.varint()} title {mc.snbt(r.nbt())}"))
            elif name == "block_entity_data":
                pos = mc.unpack_block_pos(r.u64())
                rows.append((name, f"at {tuple(p - o for p, o in zip(pos, origin))} type {r.varint()} {mc.snbt(r.nbt())}"))
            elif name == "open_sign_editor":
                pos = mc.unpack_block_pos(r.u64())
                rows.append((name, f"at {tuple(p - o for p, o in zip(pos, origin))} side {r.varint()}"))
            elif name == "level_event":
                kind = r.i32()
                pos = mc.unpack_block_pos(r.u64())
                if kind != 3003:
                    continue     # (a block that breaks is told by its block update here)
                rows.append((name, f"{kind} at {tuple(p - o for p, o in zip(pos, origin))} data {r.i32()}"))
            elif name == "stop_sound":
                flags = r.u8()
                rows.append((name, f"source {r.varint() if flags & 1 else '*'} sound {r.str() if flags & 2 else '*'}"))
            elif name == "entity_event":
                eid, event = r.i32(), r.u8()
                if 24 <= event <= 28:
                    own_id = eid if own_id is None else own_id
                    if eid == own_id:
                        rows.append((name, f"permission level {event - 24}"))
            elif name == "add_entity":
                r.varint()
                r.take(16)
                etype = r.varint()
                pos = tuple(round(v - o, 3) for v, o in zip((r.f64(), r.f64(), r.f64()), origin))
                if etype == mc.ENTITY_TYPE["kArmorStand"]:
                    appeared.append((name, f"armor stand at {pos}"))
                elif st.get("section") == "gamemode" and etype == mc.ENTITY_TYPE["kPlayer"]:
                    appeared.append((name, f"a player at {pos}"))     # who was a spectator, shown again
                elif st.get("section") == "eggs" and etype in EGG_KINDS:
                    # What an egg made: where, and that it looks straight ahead with its head the
                    # way its body looks - which way that is was drawn at random. (Not what a
                    # vanilla /kill drops, nor a player shown again.)
                    mc.read_lp_vec3(r)
                    pitch, yaw, head = r.i8(), r.i8(), r.i8()
                    kind = next(k for k, v in mc.ENTITY_TYPE.items() if v == etype)
                    appeared.append((name, f"{kind} at {pos} pitch {pitch} head {'the way it looks' if head == yaw else head}"))
            elif name in ("set_held_slot", "container_set_slot", "set_cursor_item") and st.get("section") in ("eggs", "clear"):
                if name == "set_held_slot":
                    rows.append((name, f"slot {r.varint()}"))
                elif name == "set_cursor_item":
                    rows.append((name, _canonical(mc.read_item(r))))
                else:
                    # (Compared as values: vanilla writes a patch's components, and a tag's entries,
                    # in the order of its maps; this server keeps one form of each - docs/architecture.md.)
                    container, _state, slot = r.varint(), r.varint(), r.i16()
                    rows.append((name, f"container {container} slot {slot} {_canonical(mc.read_item(r))}"))
            elif name == "game_event" and st.get("section") == "weather":
                rows.append((name, f"{r.u8()} with {r.f32()!r}"))
            elif name in ("game_event", "player_abilities", "player_info_update", "set_entity_data") and st.get("section") != "gamemode":
                continue
            elif name == "game_event":
                rows.append((name, f"{r.u8()} with {r.f32()}"))
            elif name == "player_abilities":
                rows.append((name, f"flags {r.u8()} flying at {round(r.f32(), 4)} walking at {round(r.f32(), 4)}"))
            elif name == "player_info_update":
                if r.u8() == 0b100:     # UPDATE_GAME_MODE alone
                    names = {mc.offline_uuid(n): "AB"[i] for i, n in enumerate(rec["names"][:2])}
                    rows.append((name, ", ".join(f"{names[r.uuid()]} is in mode {r.varint()}" for _ in range(r.varint()))))
            elif name == "set_entity_data":
                eid = r.varint()
                data = mc.read_entity_data(r)
                if 0 in data:           # Entity.DATA_SHARED_FLAGS_ID: 0x20 is "invisible"
                    row = (name, f"{'its own' if eid == own_id else 'another'} flags {data[0][1]}")
                    # What a client is left with: vanilla shows an entity with the data of its last
                    # update (ServerEntity.trackedDataValues) and what changed since behind it; ours
                    # shows it as it is (docs/architecture.md). Of two in a row the second counts.
                    if rows and rows[-1][0] == name and rows[-1][1].split(" flags ")[0] == row[1].split(" flags ")[0]:
                        rows.pop()
                    rows.append(row)
            elif name == "set_camera":
                rows.append((name, "its own eyes" if r.varint() == own_id else "another's"))
            elif name == "player_rotation":
                rows.append((name, f"yaw {r.f32()!r} {'by' if r.bool() else 'to'}, pitch {r.f32()!r} {'by' if r.bool() else 'to'}"))
            elif name == "transfer":
                rows.append((name, f"to {r.str()!r} port {r.varint()} with {dict((r.str(), r.str()) for _ in range(r.varint()))}"))
            elif name == "swing_animation":
                if st.get("section") != "entities":
                    continue     # (a bot's own swings elsewhere are swing_probe.py's)
                eid, hand, kind, ticks = r.varint(), r.varint(), r.varint(), r.varint()
                rows.append((name, f"{whose(eid)} arm: hand {hand} animation {kind} for {ticks} ticks"))
            elif name == "update_attributes":
                # Of each attribute its base and all its modifiers - in the order of the attributes'
                # ids: a vanilla server's is that of a set of objects, another every run.
                eid, told = r.varint(), {}
                for _ in range(r.varint()):
                    attribute, base = r.varint(), r.f64()
                    told[attribute] = (base, [(r.str(), r.f64(), r.varint()) for _ in range(r.varint())])
                r.done()
                kept = {a: v for a, v in told.items() if eid == own_id or a in SHOWN_ATTRIBUTES}
                if kept:
                    # (Another's, as it appears, goes where its add_entity goes: to the end of the step.)
                    (rows if eid == own_id else appeared).append(
                        (name, ("its own: " if eid == own_id else "another's: ") +
                         "; ".join(f"{ATTRIBUTE_NAMES[a]} {base!r} {modifiers}" for a, (base, modifiers) in sorted(kept.items()))))
            elif name == "remove_entities" and st.get("section") == "gamemode":
                rows.append((name, f"{r.varint()} of them"))            # a player who became a spectator
            elif name == "commands":
                tree = parse_tree(r)
                rows.append(("  (not compared)", f"a command tree: {sorted(tree['children'])}"))
        if blocks:
            rows.append(("blocks", str(sorted(blocks.items()))))
        if st.get("section") == "effect":
            # What a husk and a spider leave is drawn: how many stacks, and of what - so neither the
            # items that appear nor the answer to their being taken away is compared.
            if st["step"].startswith("/kill @e[type=item"):
                rows, appeared = [("  (not compared)", "what the dead left, taken away")], []
            elif st["step"].startswith("/kill @e[tag=fh"):
                appeared = [row for row in appeared if row != ("add_entity", "an item")]
        key, again = st["step"], 1
        while key in out:            # a step that is taken more than once is told apart by its turn
            again += 1
            key = f'{st["step"]} ({again})'
        out[key] = rows + sorted(appeared, key=lambda row: (row[0][0] == "~", row[1] if row[0][0] == "~" else ""))    # (stable: what came, then what went)
    return out, tree


REACHES = " (A in the nether)"    # how the steps of commands that reach into another dimension end


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    verbose = "-v" in sys.argv
    for who in ("A", "B", "C"):
        right, tree_ours = _normalise(ours, who, None)
        commands = set(tree_ours["children"]) if tree_ours else set()
        left, tree_ref = _normalise(ref, who, commands)
        right, _ = _normalise(ours, who, commands)
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        for step in left:
            x, y = left[step], right.get(step, [])
            if who == "C" and not x and not y:      # (C is there for one step)
                continue
            notes = [r[1] for r in x + y if r[0] == "  (not compared)"]
            x = [r for r in x if r[0] != "  (not compared)"]
            y = [r for r in y if r[0] != "  (not compared)"]
            # A command that reaches into another dimension is answered when that dimension's game has said its
            # part - a loop or two behind what the source's own game did in the tick it was typed
            # (docs/conventions/dimensions.md, "Where this differs from vanilla": 5). The rows are the same ones.
            if x != y and step.endswith(REACHES) and sorted(x) == sorted(y):
                print(f"== {step}: same rows, the answer a loop later ({len(x)} / {len(y)} rows)")
                continue
            print(f"== {step}: {'same' if x == y else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
            different += x != y
            for i in range(max(len(x), len(y)) if x != y else 0):
                lhs = x[i] if i < len(x) else ("", "")
                rhs = y[i] if i < len(y) else ("", "")
                if lhs != rhs or verbose:
                    print(f"   {'  ' if lhs == rhs else '| '}{lhs[0]:16s}{lhs[1]}\n   {'  ' if lhs == rhs else '| '}{rhs[0]:16s}{rhs[1]}")
            if notes and verbose:
                print("   not compared: " + "; ".join(notes)[:300])
        if tree_ours and tree_ref:
            problems, extra = compare_trees(tree_ours, tree_ref)
            # Known, and in docs/architecture.md: vanilla completes /op and /deop itself.
            known = [p for p in problems if p in ("/op targets: suggestions is None, vanilla's 'minecraft:ask_server'",
                                                  "/deop targets: suggestions is None, vanilla's 'minecraft:ask_server'")]
            problems = [p for p in problems if p not in known]
            extra = extra + ["(known) " + p for p in known]
            print(f"== the command tree {who} has at the end: {'same, as far as ours goes' if not problems else 'DIFFERENT'} "
                  f"({len(tree_ours['children'])} commands of vanilla's {len(tree_ref['children'])}; "
                  f"{len(extra)} nodes of theirs are not in ours)")
            for p in problems:
                print("   | " + p)
            different += bool(problems)
            if verbose:
                for e in extra:
                    print("   not in ours: " + e)
    print(f"{different} steps differ")
    return different


def main() -> int:
    only = {word for arg in sys.argv if arg.startswith("--only=") for word in arg[len("--only="):].split(",") if word}
    sys.argv = [arg for arg in sys.argv if not arg.startswith("--only=")]
    if only and not any(word in name for name in SECTIONS for word in only):    # (a word may be another probe's)
        print(f"--only names no section; there are: {', '.join(SECTIONS)}")
        return 2
    if len(sys.argv) >= 4 and sys.argv[1] == "record":
        names = (sys.argv[4], sys.argv[5]) if len(sys.argv) >= 6 else ("ProbeE", "ProbeF")
        if len(sys.argv) < 7:
            raise SystemExit("record <port> <out.json> <name A> <name B> <console>: the console keeps the servers in step - compare.py has one")
        record(int(sys.argv[2]), sys.argv[3], *names, sys.argv[6], only or None)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":   # -v: every row, and what is not compared
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    if len(sys.argv) == 4 and sys.argv[1] == "vectors":
        vectors(sys.argv[2], sys.argv[3])
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
