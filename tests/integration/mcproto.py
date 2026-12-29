# SPDX-License-Identifier: GPL-3.0-or-later
"""A deliberately independent Minecraft protocol client for integration tests (stdlib only).

Nothing here shares code with the server: wire primitives, framing, zlib, AES-CFB8 (libcrypto
through ctypes), X25519 and RSA are re-implemented, and packets are addressed by *name* using the id
tables parsed from the generated header. If the server and this client agree, a framing, crypto
or compression bug on either side would have to be mirrored exactly to go unnoticed.

It does NOT prove a packet layout matches the vanilla client - layouts are checked against the
vanilla jar when they are written (see the mc-reference skill).
"""
from __future__ import annotations

import base64
import ctypes
import ctypes.util
import hashlib
import hmac
import itertools
import math
import os
import re
import select
import socket
import struct
import sys
import threading
import time
import weakref
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


# ----------------------------------------------------------------------------- generated ids

def _gen_dir() -> Path:
    cur = (ROOT / "src/proto/gen/current.hpp").read_text()
    return ROOT / "src" / re.search(r'#define PROTO_GEN_DIR "([^"]+)"', cur).group(1)


def load_ids() -> dict:
    """{'play': {'cb': {'login': 0x32, ...}, 'sb': {...}}, ...} from packet_ids.hpp."""
    text = (_gen_dir() / "packet_ids.hpp").read_text()
    out: dict = {}
    for state, body in re.findall(r"\nnamespace (\w+) \{\n(.*?)\n\}  // namespace \1\n", text, re.S):
        if state in ("cb", "sb"):
            continue
        for d, inner in re.findall(r"namespace (cb|sb) \{\n(.*?)\}  // namespace \1", body, re.S):
            names = re.findall(r'^\s+"([^"]+)",$', inner, re.M)
            out.setdefault(state, {})[d] = {n: i for i, n in enumerate(names)}
    return out


def load_meta() -> dict:
    text = (_gen_dir() / "meta.hpp").read_text()
    return {
        "protocol": int(re.search(r"kProtocolVersion = (\d+)", text).group(1)),
        "version": re.search(r'kVersionName = "([^"]+)"', text).group(1),
        "world_version": int(re.search(r"kWorldVersion = (\d+)", text).group(1)),
    }


def _constants(header: str, namespace: str) -> dict[str, int]:
    """{'kStone': 1, ...} from one namespace of a generated header."""
    text = (_gen_dir() / header).read_text()
    body = re.search(r"namespace %s \{(.*?)\}  // namespace %s" % (re.escape(namespace), re.escape(namespace)), text, re.S).group(1)
    return {m.group(1): int(m.group(2)) for m in re.finditer(r"inline constexpr unsigned (k\w+) = (\d+);", body)}


def load_sound_ids() -> dict[str, int]:
    """{'item.saddle.unequip': 1913, ...}: every entry of the registry of sounds, by its name without the namespace."""
    text = (_gen_dir() / "items.hpp").read_text()
    body = re.search(r"kSoundEventNames\[\d+\] = \{(.*?)\n\};", text, re.S).group(1)
    return {name: i for i, name in enumerate(re.findall(r'"minecraft:([^"]+)"', body))}


def load_registry(ns: str) -> list[str]:
    text = (_gen_dir() / "registries.hpp").read_text()
    body = re.search(r"\nnamespace %s \{.*?\n\}  // namespace %s\n" % (ns, ns), text, re.S).group(0)
    return re.findall(r'^\s+"([^"]+)",$', body, re.M)


def load_names(header: str, array: str, within: str = "") -> list[str]:
    """The names of a registry in the order of their numbers, as an array of a generated header has them - the first of that name
    behind `namespace <within>`."""
    text = (_gen_dir() / header).read_text()
    text = text[text.index(f"namespace {within} {{"):] if within else text
    return re.findall(r'"([^"]+)"', re.search(r" %s\[\w+\] = \{(.*?)\};" % array, text, re.S).group(1))


def load_structures() -> dict[str, int]:
    """{'fortress': 23, ...}: the structures, each by its place in the registry (which no client is told)."""
    text = (_gen_dir() / "worldgen_structures.hpp").read_text()
    rows = re.findall(r'^    \{"minecraft:([\w/]+)", Type::', text, re.M)
    assert rows, "worldgen_structures.hpp has its structures in another form than this reads"
    return {name: i for i, name in enumerate(rows)}


IDS = load_ids()
NAMES = {state: {i: name for name, i in ways["cb"].items()} for state, ways in IDS.items() if "cb" in ways}     # ...and what comes, by its id
META = load_meta()
BLOCK = _constants("blocks.hpp", "proto::gen::block")   # default block state id per block: BLOCK["kStone"]
ITEM = _constants("items.hpp", "proto::gen::item")      # item registry id: ITEM["kStone"]
ENTITY_TYPE = _constants("entities.hpp", "proto::gen::entity_type")  # ENTITY_TYPE["kPlayer"]
SERIALIZER = _constants("entities.hpp", "serializer")   # entity-data value types: SERIALIZER["kByte"]
POSE = _constants("entities.hpp", "proto::gen::pose")
# Entity-data accessor ids of a player, by the class that defines them.
DATA = {**_constants("entities.hpp", "entity"), **_constants("entities.hpp", "living_entity"),
        **_constants("entities.hpp", "avatar"), **_constants("entities.hpp", "player")}
ITEM_DATA = _constants("entities.hpp", "item_entity")   # ...and of an item entity: ITEM_DATA["kItem"]
CART_DATA = {**_constants("entities.hpp", "vehicle_entity"), **_constants("entities.hpp", "abstract_minecart"),    # ...of a cart: its hits, the
             **_constants("entities.hpp", "minecart_furnace"), **_constants("entities.hpp", "minecart_command_block")}  # block it shows, its fire, its command
HANGING_DATA = _constants("entities.hpp", "hanging_entity")  # ...of what hangs on a block: kDirection
FRAME_DATA, PAINTING_DATA = _constants("entities.hpp", "item_frame"), _constants("entities.hpp", "painting")
CUSHION_DATA = _constants("entities.hpp", "cushion")
CRYSTAL_DATA = _constants("entities.hpp", "end_crystal")   # ...of an end crystal: CRYSTAL_DATA["kBeamTarget"]
COMPONENT = _constants("items.hpp", "proto::gen::component")  # data component type ids: COMPONENT["kDamage"]
EQUIPMENT_SLOT = _constants("entities.hpp", "proto::gen::equipment_slot")
SWING = _constants("entities.hpp", "proto::gen::swing_animation")   # SwingAnimationType ids: SWING["kWhack"]
TNT_DATA = _constants("entities.hpp", "primed_tnt")     # entity-data accessors of primed TNT: TNT_DATA["kFuse"]
FALLING_DATA = _constants("entities.hpp", "falling_block")   # ...of a falling block: FALLING_DATA["kStartPos"]
ORB_DATA = _constants("entities.hpp", "experience_orb")      # ...of an experience orb: ORB_DATA["kValue"]
AGEABLE_DATA = {**_constants("entities.hpp", "ageable_mob"), **_constants("entities.hpp", "chicken")}   # ...of what can be a baby, and a chicken
COW_DATA = _constants("entities.hpp", "cow")              # ...of a cow: its variant, its sound variant
MOOSHROOM_DATA = _constants("entities.hpp", "mushroom_cow")   # ...of a mooshroom: MOOSHROOM_DATA["kType"]
SHEEP_DATA = _constants("entities.hpp", "sheep")          # ...of a sheep: SHEEP_DATA["kWool"] (a DyeColor, and 16 for one that is shorn)
MOB_DATA = _constants("entities.hpp", "mob")              # ...of a Mob: MOB_DATA["kMobFlags"] (1 NoAI, 2 left-handed, 4 aggressive)
ZOMBIE_DATA = _constants("entities.hpp", "zombie")        # ...of a zombie: ZOMBIE_DATA["kBaby"]
CREEPER_DATA = _constants("entities.hpp", "creeper")      # ...of a creeper: its swelling (1 or -1), whether it is charged, lit
SPIDER_DATA = _constants("entities.hpp", "spider")        # ...of a spider: SPIDER_DATA["kFlags"] (1 at a wall)
SKELETON_DATA = _constants("entities.hpp", "skeleton")    # ...of a skeleton: SKELETON_DATA["kStrayConversion"] (it shakes)
BOGGED_DATA = _constants("entities.hpp", "bogged")        # ...of a bogged: BOGGED_DATA["kSheared"]
COPPER_GOLEM_DATA = _constants("entities.hpp", "copper_golem")  # ...of a copper golem: kWeatherState (0 unaffected .. 3 oxidized), kCopperGolemState
ARMADILLO_DATA = _constants("entities.hpp", "armadillo")  # ...of an armadillo: ARMADILLO_DATA["kArmadilloState"] (0 idle, 1 rolling, 2 scared, 3 unrolling)
ZOGLIN_DATA = _constants("entities.hpp", "zoglin")        # ...of a zoglin: ZOGLIN_DATA["kBaby"]
HOGLIN_DATA = _constants("entities.hpp", "hoglin")        # ...of a hoglin: HOGLIN_DATA["kImmuneToZombification"]
SNIFFER_DATA = _constants("entities.hpp", "sniffer")      # ...of a sniffer: SNIFFER_DATA["kState"] (a Sniffer.State's id), ["kDropSeedAtTick"]
ENDERMAN_DATA = _constants("entities.hpp", "enderman")    # ...of an enderman: the block it carries, whether it is creepy, stared at
SHULKER_DATA = _constants("entities.hpp", "shulker")      # ...of a shulker: the face it sits on, how far it is open, its colour
THROWN_DATA = _constants("entities.hpp", "throwable_item_projectile")    # ...of what is thrown: THROWN_DATA["kItemStack"]
EYE_DATA = _constants("entities.hpp", "eye_of_ender")     # ...of an eye that was thrown: EYE_DATA["kItemStack"]
ARROW_DATA = {**_constants("entities.hpp", "abstract_arrow"), **_constants("entities.hpp", "arrow")}   # ...of an arrow: ARROW_DATA["kInGround"]
TRIDENT_DATA = _constants("entities.hpp", "thrown_trident")   # ...of a trident, beside an arrow's own: TRIDENT_DATA["kIdLoyalty"], ["kIdFoil"]
CLOUD_DATA = _constants("entities.hpp", "area_effect_cloud")  # ...of a cloud: its radius, whether it waits, its particle
ITEM_SPAWNER_DATA = _constants("entities.hpp", "ominous_item_spawner")  # ...of what hangs over a trial spawner's players: its stack
BLAZE_DATA = _constants("entities.hpp", "blaze")          # ...of a blaze: BLAZE_DATA["kFlags"] (1 charged)
FIREBALL_DATA = _constants("entities.hpp", "fireball")    # ...of a fireball: FIREBALL_DATA["kItemStack"]
ROCKET_DATA = _constants("entities.hpp", "firework_rocket_entity")    # ...of a firework rocket: its stack, whom it is attached to, whether it was shot at an angle
HOOK_DATA = _constants("entities.hpp", "fishing_hook")    # ...of a fishing hook: the id of whom it is in and one, whether something bites
SNOW_GOLEM_DATA = _constants("entities.hpp", "snow_golem")  # ...of a snow golem: SNOW_GOLEM_DATA["kPumpkin"] (16 with it, 0 without)
POLAR_BEAR_DATA = _constants("entities.hpp", "polar_bear")   # ...of a polar bear: POLAR_BEAR_DATA["kStanding"]
IRON_GOLEM_DATA = _constants("entities.hpp", "iron_golem")  # ...of an iron golem: IRON_GOLEM_DATA["kFlags"] (1 built by a player)
CHESTED_HORSE_DATA = _constants("entities.hpp", "abstract_chested_horse")   # ...of one that may carry a chest: ["kIdChest"], whether it does
LLAMA_DATA = _constants("entities.hpp", "llama")            # ...and of a llama: ["kStrength"], ["kVariant"]
HORSE_DATA = _constants("entities.hpp", "abstract_horse")   # ...of a horse of any kind: HORSE_DATA["kIdFlags"] (2 tame, 8 bred, 16 it grazes)
COAT_DATA = _constants("entities.hpp", "horse")           # ...of a horse: COAT_DATA["kIdTypeVariant"] (its coat, and its markings << 8)
CAT_DATA = _constants("entities.hpp", "cat")              # ...of a cat: its variant, its sound variant
VILLAGER_DATA = {**_constants("entities.hpp", "abstract_villager"), **_constants("entities.hpp", "villager")}  # ...of a villager:
                                                               # its kind, its trade, its level (["kVillagerData"]), how long its head shakes
ZOMBIE_VILLAGER_DATA = _constants("entities.hpp", "zombie_villager")    # ...the same of a zombie villager
ZOMBIE_NAUTILUS_DATA = _constants("entities.hpp", "zombie_nautilus")    # ...of a zombie nautilus: its variant
CAMEL_DATA = _constants("entities.hpp", "camel")          # ...of a camel: CAMEL_DATA["kLastPoseChangeTick"] (less than nothing: it lies since)
PIG_DATA = _constants("entities.hpp", "pig")              # ...of a pig: PIG_DATA["kBoostTime"] (how long it runs for its rider's carrot), its variant
STRIDER_DATA = _constants("entities.hpp", "strider")      # ...of a strider: its boost time, whether it shivers (STRIDER_DATA["kSuffocating"])
GOAT_DATA = _constants("entities.hpp", "goat")            # ...of a goat: whether it screams (GOAT_DATA["kIsScreamingGoat"]), which horns it has
GLOW_SQUID_DATA = _constants("entities.hpp", "glow_squid")   # ...of a glow squid: GLOW_SQUID_DATA["kDarkTicksRemaining"]
DOLPHIN_DATA = _constants("entities.hpp", "dolphin")      # ...of a dolphin: whether it was given a fish (DOLPHIN_DATA["kGotFish"]), ["kMoistnessLevel"]
DRAGON_DATA = _constants("entities.hpp", "ender_dragon")  # ...of a dragon: DRAGON_DATA["kPhase"], what it is about
BOAT_DATA = {**_constants("entities.hpp", "vehicle_entity"), **_constants("entities.hpp", "abstract_boat")}   # ...of a boat: its hits, its paddles, how long it rocks over bubbles
CREAKING_DATA = _constants("entities.hpp", "creaking")    # ...of a creaking: whether it may move, is after somebody, falls to pieces, its heart
FROG_DATA = _constants("entities.hpp", "frog")            # ...of a frog: its variant (0 cold, 1 temperate, 2 warm), whom its tongue is out for
WARDEN_DATA = _constants("entities.hpp", "warden")        # ...of a warden: how angry it is at whom it is angriest at, or is after
FISH_DATA = _constants("entities.hpp", "abstract_fish")   # ...of a fish: FISH_DATA["kFromBucket"]
TROPICAL_FISH_DATA = _constants("entities.hpp", "tropical_fish")    # ...of a tropical fish: its pattern and two colours in one int
SALMON_DATA = _constants("entities.hpp", "salmon")        # ...of a salmon: SALMON_DATA["kType"] (0 small, 1 medium, 2 large)
PUFFERFISH_DATA = _constants("entities.hpp", "pufferfish")    # ...of a pufferfish: PUFFERFISH_DATA["kPuffState"]
AXOLOTL_DATA = _constants("entities.hpp", "axolotl")      # ...of an axolotl: its variant, whether it was in a bucket
SULFUR_CUBE_DATA = _constants("entities.hpp", "sulfur_cube")    # ...of a sulfur cube: SULFUR_CUBE_DATA["kFromBucket"]
TADPOLE_DATA = _constants("entities.hpp", "tadpole")      # ...of a tadpole: TADPOLE_DATA["kAgeLocked"]
TURTLE_DATA = _constants("entities.hpp", "turtle")        # ...of a turtle: whether it has an egg (TURTLE_DATA["kHasEgg"]), whether it digs
MENUS = _constants("static_ids.hpp", "menu")            # menu types: MENUS["kGeneric9x3"]
BLOCK_ENTITY = _constants("static_ids.hpp", "block_entity_type")
SOUND = _constants("static_ids.hpp", "sound")           # the sounds the server sends by itself: SOUND["kBlockChestOpen"]
SOUND_IDS = load_sound_ids()                             # ...and every one there is: SOUND_IDS["item.saddle.unequip"]
AMBIENT_SOUNDS = {v for k, v in SOUND.items() if k.startswith("kEntity") and k.endswith(("Ambient", "AmbientBaby"))}    # Mob.getAmbientSound, of the mobs that think
AMBIENT_SOUNDS.add(SOUND["kEntitySkeletonHorseAmbientWater"])
AMBIENT_SOUNDS.add(SOUND["kEntitySnifferIdle"])     # (a sniffer's is named otherwise)
AMBIENT_SOUNDS |= {SOUND[k] for k in ("kEntityCatPurreow", "kEntityCatRoyalPurreow", "kEntityBabyCatPurreow")}  # (...and one of two of a cat that is tame)
AMBIENT_SOUNDS |= {SOUND_IDS["entity.allay.ambient_with_item"], SOUND_IDS["entity.allay.ambient_without_item"]}
AMBIENT_SOUNDS.add(SOUND["kEntityTurtleAmbientLand"])
PARTICLE = _constants("static_ids.hpp", "particle")
EFFECT = _constants("effects.hpp", "proto::gen::effect")   # minecraft:mob_effect ids: EFFECT["kSpeed"]
VILLAGER_TYPE = _constants("static_ids.hpp", "villager_type")   # minecraft:villager_type ids: VILLAGER_TYPE["kDesert"]
VILLAGER_PROFESSION = _constants("static_ids.hpp", "villager_profession")   # ...and minecraft:villager_profession's: ["kNitwit"]
ARGUMENT = _constants("command_data.hpp", "argument")   # command argument types the server names: ARGUMENT["kVec3"]
SUGGESTION = _constants("command_data.hpp", "suggestion")   # minecraft:command_suggestion_type: SUGGESTION["kAskServer"]
CONTEXT_KEY_SETS = load_names("command_data.hpp", "kContextKeySets")    # what a loot table, a predicate, a provider is checked in, by its number
ATTRIBUTE = _constants("attributes.hpp", "proto::gen::attribute")   # minecraft:attribute ids: ATTRIBUTE["kGravity"]
DAMAGE_TYPE = {name: i for i, name in enumerate(load_registry("damage_type"))}   # DAMAGE_TYPE["minecraft:fall"]: its id on the wire
STEP = _constants("steps.hpp", "sound")                 # what a step or a stroke in water sounds like: STEP["kEntityCowStep"], STEP["kBlockGrassStep"]
STEP_SOUNDS = set(STEP.values())
GAME_EVENT = _constants("static_ids.hpp", "game_event")   # minecraft:game_event ids: GAME_EVENT["kBlockPlace"]
DEBUG_SUBSCRIPTION = _constants("static_ids.hpp", "debug_subscription")   # minecraft:debug_subscription ids: ["kEntityPaths"]
PATH_TYPE = _constants("mobs.hpp", "proto::gen::path")    # PathType ids: PATH_TYPE["kWalkable"] (kTypeCount is among them)


def _minds() -> list[str]:
    """The entity types that have a mind (gen::mobs::kMobOf: 255 is one that has none), as ENTITY_TYPE names them."""
    body = re.search(r"kMobOf\[[^\]]*\] = \{([^}]*)\}", (_gen_dir() / "mobs.hpp").read_text()).group(1)
    rows = [int(v) for v in body.split(",") if v.strip()]
    return [name for name, at in ENTITY_TYPE.items() if at < len(rows) and rows[at] != 255]


MINDS = _minds()                                          # ["kArmadillo", "kBlaze", ...]


def load_item_table() -> dict[str, dict]:
    """{'diamond_helmet': {'max_stack': 1, 'equip_sound': 68, 'equip_slot': 5, ...}} from the generated kItems table."""
    text = (_gen_dir() / "block_tables.hpp").read_text()
    body = re.search(r"ItemInfo kItems\[\d+\] = \{\n(.*?)\n\};", text, re.S).group(1)
    out = {}
    for m in re.finditer(r"\{(\d+), (\d+), (\d+), 0x([0-9A-F]+), (\d+), 0x([0-9A-F]+), (\d+), (\d+), (\d+), item_kind::(\w+)\},  // (\w+)",
                         body):
        block, sound, stack, flags, slot, swing, fuel, fuel_fast, remainder, kind, name = m.groups()
        out[name] = {"block": int(block), "equip_sound": int(sound), "max_stack": int(stack), "flags": int(flags, 16), "equip_slot": int(slot),
                     "attack_swing": (int(swing, 16) >> 6, int(swing, 16) & 0x3F),   # (SwingAnimationType, ticks)
                     "fuel_ticks": int(fuel), "fuel_ticks_fast": int(fuel_fast), "remainder": int(remainder),
                     "kind": kind}   # the class whose use the server implements: "kBucket", "kSpawnEgg", or "kPlain"
    assert len(out) == ITEM["kCount"], (len(out), ITEM["kCount"])
    return out


ITEM_INFO = load_item_table()   # ITEM_INFO["diamond_helmet"]["equip_sound"]


# ----------------------------------------------------------------------------- wire primitives

def varint(n: int) -> bytes:
    n &= 0xFFFFFFFF
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        out.append(b | (0x80 if n else 0))
        if not n:
            return bytes(out)


def mc_str(s: str) -> bytes:
    raw = s.encode()
    return varint(len(raw)) + raw


class Reader:
    # (A run of all scenarios reads some hundred million numbers with these: the ones that packets are made of are written out.)
    __slots__ = ("d", "i")

    def __init__(self, data: bytes):
        self.d = data
        self.i = 0

    def take(self, n: int) -> bytes:
        i = self.i
        end = i + n
        if end > len(self.d):
            raise AssertionError(f"short packet: want {n} bytes at {i}, have {len(self.d)}")
        self.i = end
        return self.d[i:end]

    def varint(self) -> int:
        d, i = self.d, self.i
        if i < len(d) and d[i] < 0x80:      # (one byte: nearly every one)
            self.i = i + 1
            return d[i]
        v = 0
        for shift in range(0, 35, 7):
            b = self.take(1)[0]
            v |= (b & 0x7F) << shift
            if not b & 0x80:
                return v
        raise AssertionError("varint too long")

    def varlong(self) -> int:
        v = 0
        for shift in range(0, 70, 7):
            b = self.take(1)[0]
            v |= (b & 0x7F) << shift
            if not b & 0x80:
                return v - (1 << 64) if v >> 63 else v
        raise AssertionError("varlong too long")

    def u8(self) -> int:
        i = self.i
        if i >= len(self.d):
            self.take(1)        # (which says how short it is)
        self.i = i + 1
        return self.d[i]

    def i8(self) -> int: return struct.unpack(">b", self.take(1))[0]
    def u32(self) -> int: return struct.unpack(">I", self.take(4))[0]
    def bool(self) -> bool: return self.u8() != 0
    def i16(self) -> int: return struct.unpack(">h", self.take(2))[0]
    def i32(self) -> int: return struct.unpack(">i", self.take(4))[0]
    def i64(self) -> int: return struct.unpack(">q", self.take(8))[0]
    def u64(self) -> int: return struct.unpack(">Q", self.take(8))[0]
    def f32(self) -> float: return struct.unpack(">f", self.take(4))[0]
    def f64(self) -> float: return struct.unpack(">d", self.take(8))[0]
    def svarint(self) -> int: return struct.unpack(">i", struct.pack(">I", self.varint()))[0]
    def str(self) -> str: return self.take(self.varint()).decode()
    def uuid(self) -> str: return self.take(16).hex()
    def byte_array(self) -> bytes: return self.take(self.varint())
    def long_array(self) -> list[int]: return [self.u64() for _ in range(self.varint())]
    def remaining(self) -> int: return len(self.d) - self.i

    def nbt(self):
        """One nameless tag (NbtIo.readAnyTag) as a Python value; None for TAG_End."""
        t = self.u8()
        return None if t == 0 else self._nbt_payload(t)

    def _nbt_payload(self, t: int):
        if t == 1: return Byte(self.i8())
        if t == 2: return Short(self.i16())
        if t == 3: return self.i32()
        if t == 4: return Long(self.i64())
        if t == 5: return Float(self.f32())
        if t == 6: return Double(self.f64())
        if t == 7: return ByteArray(self.take(self.i32()))
        if t == 8: return _mutf8_decode(self.take(struct.unpack(">H", self.take(2))[0]))
        if t == 9:
            of, n = self.u8(), self.i32()
            assert n >= 0 and (of != 0 or n == 0), (of, n)
            out = [self._nbt_payload(of) for _ in range(n)]
            # ListTag.addAndUnwrap: {"": x} in a list of compounds stands for x.
            return [x[""] if isinstance(x, dict) and list(x) == [""] else x for x in out] if of == 10 else out
        if t == 10:
            out = {}
            while True:
                of = self.u8()
                if of == 0:
                    return out
                name = _mutf8_decode(self.take(struct.unpack(">H", self.take(2))[0]))
                out[name] = self._nbt_payload(of)
        if t == 11: return IntArray(self.i32() for _ in range(self.i32()))
        if t == 12: return LongArray(self.i64() for _ in range(self.i32()))
        raise AssertionError(f"no such tag type: {t}")

    def done(self) -> None:
        assert self.i == len(self.d), f"{len(self.d) - self.i} trailing bytes"


_READ: dict[tuple, object] = {}


def read_once(read, r: Reader):
    """read(r), of a packet that is the same for thousands of clients - the registries, the tags, the tree of commands: most of what a
    join costs one -, and nothing of it left. The same bytes are read once: whoever comes after is given what was made of them
    then, and so nobody may change it. (run.py has read them before it forks for its scenarios.)"""
    body = bytes(r.d[r.i:])
    if (read, body) not in _READ:
        made = read(r)
        r.done()
        _READ[(read, body)] = made
    r.i = len(r.d)
    return _READ[(read, body)]


# ----------------------------------------------------------------------------- NBT
#
# Tags as Python values, both ways, written from NbtIo and the TagTypes of the jar. A string is
# a str, a compound a dict, a list a list, TAG_Int an int; the other numbers and the arrays are
# the small classes below, so that a value says which tag it is. snbt() prints a value the way
# /data would, compounds sorted by name: the thing to compare.

class Byte(int): pass
class Short(int): pass
class Long(int): pass
class Float(float): pass
class Double(float): pass
class ByteArray(bytes): pass
class IntArray(tuple): pass
class LongArray(tuple): pass


def _mutf8_decode(b: bytes) -> str:
    """DataInput.readUTF: UTF-16 units in one, two or three bytes each."""
    if b.isascii() or (max(b) < 0xED and 0xC0 not in b):      # as in UTF-8, but for NUL and from the surrogates' bytes on
        return b.decode()
    units = []
    i = 0
    while i < len(b):
        c = b[i]
        if c < 0x80:
            units.append(c)
            i += 1
        elif c & 0xE0 == 0xC0:
            units.append((c & 0x1F) << 6 | (b[i + 1] & 0x3F))
            i += 2
        else:
            assert c & 0xF0 == 0xE0, f"not modified UTF-8: {b.hex()}"
            units.append((c & 0x0F) << 12 | (b[i + 1] & 0x3F) << 6 | (b[i + 2] & 0x3F))
            i += 3
    return struct.pack(f"<{len(units)}H", *units).decode("utf-16-le", "surrogatepass")


def _mutf8_encode(s: str) -> bytes:
    """DataOutput.writeUTF."""
    out = bytearray()
    raw = s.encode("utf-16-le", "surrogatepass")
    for (u,) in struct.iter_unpack("<H", raw):
        if 1 <= u <= 0x7F:
            out.append(u)
        elif u <= 0x7FF:
            out += bytes([0xC0 | u >> 6, 0x80 | u & 0x3F])
        else:
            out += bytes([0xE0 | u >> 12, 0x80 | (u >> 6) & 0x3F, 0x80 | u & 0x3F])
    assert len(out) <= 0xFFFF
    return struct.pack(">H", len(out)) + bytes(out)


def _nbt_type(v) -> int:
    if isinstance(v, bool): return 1
    for cls, t in ((Byte, 1), (Short, 2), (Long, 4), (Float, 5), (Double, 6), (ByteArray, 7), (IntArray, 11), (LongArray, 12)):
        if isinstance(v, cls): return t
    if isinstance(v, int): return 3
    if isinstance(v, float): return 6
    if isinstance(v, str): return 8
    if isinstance(v, (list, tuple)): return 9
    if isinstance(v, dict): return 10
    raise TypeError(f"no tag for {v!r}")


def _nbt_payload(v) -> bytes:
    t = _nbt_type(v)
    if t == 1: return struct.pack(">b", int(v))
    if t == 2: return struct.pack(">h", v)
    if t == 3: return struct.pack(">i", v)
    if t == 4: return struct.pack(">q", v)
    if t == 5: return struct.pack(">f", v)
    if t == 6: return struct.pack(">d", v)
    if t == 7: return struct.pack(">i", len(v)) + bytes(v)
    if t == 8: return _mutf8_encode(v)
    if t == 11: return struct.pack(f">i{len(v)}i", len(v), *v)
    if t == 12: return struct.pack(f">i{len(v)}q", len(v), *v)
    if t == 10:
        return b"".join(bytes([_nbt_type(x)]) + _mutf8_encode(k) + _nbt_payload(x) for k, x in v.items()) + b"\x00"
    # ListTag.write: the elements' type if they agree, else compounds - with everything that is
    # not a compound, and every compound that looks like such a wrapper, inside {"": x}.
    types = {_nbt_type(x) for x in v}
    of = 0 if not v else types.pop() if len(types) == 1 else 10

    def element(x):
        if of == 10 and (not isinstance(x, dict) or list(x) == [""]):
            return _nbt_payload({"": x})
        return _nbt_payload(x)
    return bytes([of]) + struct.pack(">i", len(v)) + b"".join(element(x) for x in v)


def nbt(v) -> bytes:
    """A value as a nameless tag - the network form. bytes pass through: a tag made by hand."""
    if isinstance(v, bytes) and not isinstance(v, ByteArray):
        return v
    return bytes([_nbt_type(v)]) + _nbt_payload(v)


def snbt(v) -> str:
    t = _nbt_type(v)
    if t == 10: return "{" + ",".join(f"{k}:{snbt(v[k])}" for k in sorted(v)) + "}"
    if t == 9: return "[" + ",".join(snbt(x) for x in v) + "]"
    if t == 8: return '"' + v.replace("\\", "\\\\").replace('"', '\\"') + '"'
    if t == 7: return "[B;" + ",".join(str(x if x < 128 else x - 256) for x in v) + "]"
    if t == 11: return "[I;" + ",".join(map(str, v)) + "]"
    if t == 12: return "[L;" + ",".join(map(str, v)) + "]"
    if t in (5, 6): return repr(float(v)) + "fd"[t - 5]
    return str(int(v)) + {1: "b", 2: "s", 3: "", 4: "L"}[t]


# ----------------------------------------------------------------------------- crypto

def _libcrypto() -> str:
    if sys.platform != "win32":
        return ctypes.util.find_library("crypto") or "libcrypto.so.3"
    # Windows: OpenSSL's DLL as MSYS2 names it (libcrypto-3-x64.dll, libcrypto-4-x64.dll), beside the
    # python that runs this or on the PATH - the UCRT64 shell has both in one directory.
    import glob
    for where in [os.path.dirname(sys.executable)] + os.environ.get("PATH", "").split(os.pathsep):
        found = sorted(glob.glob(os.path.join(where, "libcrypto-*-x64.dll")))
        if found:
            return found[-1]
    return "libcrypto-3-x64.dll"


_crypto = ctypes.CDLL(_libcrypto())
_crypto.EVP_CIPHER_CTX_new.restype = ctypes.c_void_p
_crypto.EVP_aes_128_cfb8.restype = ctypes.c_void_p
_crypto.EVP_CipherInit_ex.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int]
_crypto.EVP_CipherUpdate.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_int), ctypes.c_char_p, ctypes.c_int]


class Cfb8:
    def __init__(self, key: bytes, iv: bytes, encrypt: bool):
        self.ctx = _crypto.EVP_CIPHER_CTX_new()
        assert _crypto.EVP_CipherInit_ex(self.ctx, _crypto.EVP_aes_128_cfb8(), None, key, iv, 1 if encrypt else 0) == 1

    def update(self, data: bytes) -> bytes:
        if not data:
            return b""
        out = ctypes.create_string_buffer(len(data) + 32)
        n = ctypes.c_int(0)
        assert _crypto.EVP_CipherUpdate(self.ctx, out, ctypes.byref(n), data, len(data)) == 1
        return out.raw[:n.value]


def _der_tlv(data: bytes, i: int) -> tuple[int, bytes, int]:
    tag = data[i]
    n = data[i + 1]
    i += 2
    if n & 0x80:
        k = n & 0x7F
        n = int.from_bytes(data[i:i + k], "big")
        i += k
    return tag, data[i:i + n], i + n


def rsa_public_from_der(spki: bytes) -> tuple[int, int]:
    _, outer, _ = _der_tlv(spki, 0)             # SEQUENCE
    _, _, i = _der_tlv(outer, 0)                # AlgorithmIdentifier
    _, bits, _ = _der_tlv(outer, i)             # BIT STRING (leading unused-bits byte)
    _, key, _ = _der_tlv(bits[1:], 0)           # SEQUENCE { n, e }
    _, n_raw, j = _der_tlv(key, 0)
    _, e_raw, _ = _der_tlv(key, j)
    return int.from_bytes(n_raw, "big"), int.from_bytes(e_raw, "big")


_crypto.EVP_PKEY_Q_keygen.restype = ctypes.c_void_p
_crypto.i2d_PUBKEY.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
_crypto.EVP_MD_CTX_new.restype = ctypes.c_void_p
_crypto.EVP_MD_CTX_free.argtypes = [ctypes.c_void_p]
_crypto.EVP_get_digestbyname.restype = ctypes.c_void_p
_crypto.EVP_DigestSignInit.argtypes = [ctypes.c_void_p] * 5
_crypto.EVP_DigestSign.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.POINTER(ctypes.c_size_t), ctypes.c_char_p, ctypes.c_size_t]


class RsaKey:
    """A key pair of libcrypto's. `of`: one a name, made once a process."""
    _made: dict = {}
    # The DigestInfo of PKCS#1 v1.5, in front of the hash (RFC 8017, 9.2).
    INFO = {"sha1": bytes.fromhex("3021300906052b0e03021a05000414"), "sha256": bytes.fromhex("3031300d060960864801650304020105000420")}

    def __init__(self, bits: int = 2048):
        self.pkey = _crypto.EVP_PKEY_Q_keygen(None, None, ctypes.c_char_p(b"RSA"), ctypes.c_size_t(bits))
        assert self.pkey, "libcrypto makes no key"
        self.size = bits // 8
        out = ctypes.create_string_buffer(_crypto.i2d_PUBKEY(self.pkey, None))
        at = ctypes.c_void_p(ctypes.addressof(out))
        _crypto.i2d_PUBKEY(self.pkey, ctypes.byref(at))
        self.spki = out.raw

    @classmethod
    def of(cls, name: str) -> "RsaKey":
        if name not in cls._made:
            cls._made[name] = cls()
        return cls._made[name]

    def sign(self, data: bytes, digest: str) -> bytes:
        ctx, out, n = _crypto.EVP_MD_CTX_new(), ctypes.create_string_buffer(self.size), ctypes.c_size_t(self.size)
        assert _crypto.EVP_DigestSignInit(ctx, None, _crypto.EVP_get_digestbyname(digest.encode()), None, self.pkey) == 1
        assert _crypto.EVP_DigestSign(ctx, out, ctypes.byref(n), data, len(data)) == 1 and n.value == self.size
        _crypto.EVP_MD_CTX_free(ctx)
        return out.raw


def _pkcs1(data: bytes, digest: str, size: int) -> bytes:
    info = RsaKey.INFO[digest] + hashlib.new(digest, data).digest()
    return b"\x00\x01" + b"\xff" * (size - 3 - len(info)) + b"\x00" + info


def rsa_verify(spki: bytes, data: bytes, signature: bytes, digest: str) -> bool:
    n, e = rsa_public_from_der(spki)
    size = (n.bit_length() + 7) // 8
    return len(signature) == size and \
        pow(int.from_bytes(signature, "big"), e, n).to_bytes(size, "big") == _pkcs1(data, digest, size)


# ----------------------------------------------------------------------------- the keys of a login (net.minecraft.util.crypto)

X25519_HEAD = bytes.fromhex("302a300506032b656e032100")         # X.509 SubjectPublicKeyInfo of an X25519 key; the key is behind it


def x25519(k: bytes, u: bytes) -> bytes:
    """The Montgomery ladder of RFC 7748, 5: `k` times the point at `u`."""
    p = 2 ** 255 - 19
    n = int.from_bytes(k, "little") & ~7 & (1 << 255) - 1 | 1 << 254
    x1 = int.from_bytes(u, "little") & (1 << 255) - 1
    x2, z2, x3, z3, swap = 1, 0, x1, 1, 0
    for t in range(254, -1, -1):
        bit = n >> t & 1
        if swap ^ bit:
            x2, x3, z2, z3 = x3, x2, z3, z2
        swap = bit
        a, b, c, d = x2 + z2, x2 - z2, x3 + z3, x3 - z3
        aa, bb, da, cb = a * a % p, b * b % p, d * a % p, c * b % p
        e = aa - bb
        x3, z3 = (da + cb) ** 2 % p, x1 * (da - cb) ** 2 % p
        x2, z2 = aa * bb % p, e * (aa + 121665 * e) % p
    if swap:
        x2, z2 = x3, z3
    return (x2 * pow(z2, p - 2, p) % p).to_bytes(32, "little")


def java_random_bytes(seed: int, n: int) -> bytes:
    """new java.util.Random(seed).nextBytes, of whole ints"""
    state, out = (seed ^ 0x5DEECE66D) & (1 << 48) - 1, b""
    while len(out) < n:
        state = (state * 0x5DEECE66D + 0xB) & (1 << 48) - 1
        out += (state >> 16).to_bytes(4, "little")
    return out


def key_body(public: bytes, signature: bytes) -> bytes:
    """ServerboundKeyPacket: a client's public key, and 32 bytes with no length in front."""
    return varint(len(public)) + public + signature


class SessionKeys:
    """What a client makes of the server's `key` (SessionKeyExchange.createSessionKeys, with the server as A), from RFC 5869 and the
    jar: a key and an IV for each direction, what it signs, and what it says to Mojang."""

    def __init__(self, private: bytes, server_key: bytes, server: str, name: str, salt: int, protocol: int, authenticates: bool):
        def mac(key: bytes, data: bytes) -> bytes:
            return hmac.new(key, data, "sha256").digest()

        def derived(what: str, of: str, size: int) -> bytes:     # (HKDF-Expand, of no more than one block)
            return mac(extracted, f"{what};{of}".encode() + b"\x01")[:size]
        assert server_key[:12] == X25519_HEAD and len(server_key) == 44, server_key.hex()
        self.public = X25519_HEAD + x25519(private, b"\x09" + bytes(31))
        salted = struct.pack(">qqqq", salt, 3195254534265565831, 8302438179253405948, 6794457759077931664)
        extracted = mac(salted, x25519(private, server_key[12:]))
        peers = f"a={server};b={name}"
        self.to_client, self.to_server = (derived(way, f"{peers};protocol={protocol}", 16) for way in ("a_to_b", "b_to_a"))
        said = mac(derived("authenticate", peers, 32), server_key + b"+" + self.public)[:25]
        self.server_id = base64.b32encode(said).decode().translate(str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567", "0123456789ABCDEFGHIJKLMNOPQRSTUV"))
        self.signature = mac(derived("verify", peers, 32), b"+".join((
            struct.pack(">i", protocol), struct.pack(">q", salt), b"\x01" if authenticates else b"\x02",
            server.encode(), server_key, name.encode(), self.public)))
        seed = 1
        for b in self.signature:                                 # (Arrays.hashCode of signed bytes)
            seed = seed * 31 + (b ^ 0x80) - 0x80
        ivs = java_random_bytes((seed & 0xFFFFFFFF ^ 0x80000000) - 0x80000000, 32)
        self.client_iv, self.server_iv = ivs[:16], ivs[16:]


# ----------------------------------------------------------------------------- signed chat

def chat_payload(sender: str, session: bytes, index: int, content: str, stamp: int, salt: int, seen: list) -> bytes:
    """What a player signs of a message (PlayerChatMessage.updateSignature): 1, the link - sender, session, index -, the body - the
    salt, the time in whole seconds, the text, the signatures its sender had seen."""
    text = content.encode()
    return struct.pack(">i", 1) + bytes.fromhex(sender) + session + struct.pack(">iqqi", index, salt, stamp // 1000, len(text)) + text + \
        struct.pack(">i", len(seen)) + b"".join(seen)


def chat_checksum(seen: list) -> int:
    """LastSeenMessages.computeChecksum, over MessageSignature.checksum: Arrays.hashCode of signed bytes."""
    total = 1
    for signature in seen:
        h = 1
        for b in signature:
            h = 31 * h + (b - 256 if b > 127 else b)
        total = 31 * total + h
    return total & 0xFF or 1


class ChatModel:
    """What a vanilla client keeps of signed chat (ClientPacketListener): who has which session (PlayerInfo), the last 128
    signatures by number (MessageSignatureCache), the last twenty messages it was shown (LastSeenMessagesTracker); and what it
    signs with itself (LocalChatSession, SignedMessageChain.Encoder)."""

    def __init__(self):
        self.sessions: dict = {}        # by player: {"id", "expires", "key"} as INITIALIZE_CHAT told it
        self.checks: dict = {}          # ...and SignedMessageValidator.KeyBased's: [is the chain whole, the last (index, signature)]
        self.mojang = None              # Mojang's key, as this client has it: a session it did not sign is none
        self.numbers: list = [None] * 128
        self.shown: list = [None] * 20  # trackedMessages, oldest first
        self.offset = 0
        self.last = None                # lastTrackedMessage
        self.trust: list = []           # of each player_chat, in order: "secure", "not secure", or "error" - what is shown in its place
        self.answers = True             # False: it says nothing of what it has seen, which no client does
        self.enforced = False           # what `login` said (enforcesSecureChat): what it thinks of who has no session depends on it
        # Its own, once it has begun one (Client.begin_chat_session).
        self.key = self.session = self.uuid = None
        self.index = 0

    def told_sessions(self, r: "Reader") -> None:
        """INITIALIZE_CHAT: initializeChatSession of each - a key that Mojang did not sign for that player is no session."""
        for _ in range(r.varint()):
            who = r.uuid()
            self.sessions.pop(who, None)
            self.checks[who] = [True, None]
            if not r.bool():
                continue
            session = {"id": bytes.fromhex(r.uuid()), "expires": r.i64(), "key": r.take(r.varint())}
            signature = r.take(r.varint())
            assert len(session["key"]) <= 512 and len(signature) <= 4096
            if self.mojang and rsa_verify(self.mojang.spki, bytes.fromhex(who) + struct.pack(">q", session["expires"]) + session["key"],
                                          signature, "sha1"):
                self.sessions[who] = session

    def push(self, seen: list, signature: bytes | None) -> None:
        """MessageSignatureCache.push"""
        queue = seen + ([signature] if signature else [])
        fresh, i = set(queue), 0
        while queue and i < len(self.numbers):
            entry, self.numbers[i] = self.numbers[i], queue.pop()
            if entry is not None and entry not in fresh:
                queue.insert(0, entry)
            i += 1

    def judge(self, m: dict, seen: list) -> tuple[str, bool | None]:
        """SignedMessageValidator.updateAndValidate, ChatTrustLevel.evaluate; and whether its signature counts as seen: shown, not shown,
        or - None - as none: of who has no session ACCEPT_UNSIGNED takes the signature off (removeSignature), and a server that has
        sent one is out of step with this client from there on."""
        session = self.sessions.get(m["sender"]) if self.answers else None
        if session is None:
            return ("error", False) if self.enforced else ("not secure", None)      # (REJECT_ALL)
        check = self.checks[m["sender"]]
        now = time.time() * 1000
        whole = check[0] and now <= session["expires"] + 8 * 3600_000 and m["signature"] is not None and rsa_verify(
            session["key"], chat_payload(m["sender"], session["id"], m["index"], m["content"], m["timestamp"], m["salt"], seen),
            m["signature"], "sha256") and (check[1] is None or check[1] == (m["index"], m["signature"]) or m["index"] > check[1][0])
        check[0] = whole
        if not whole:
            return "error", False
        check[1] = (m["index"], m["signature"])
        return "secure" if now <= m["timestamp"] + 7 * 60_000 else "not secure", True

    def processed(self, signature: bytes, shown: bool) -> int:
        """markMessageAsProcessed: LastSeenMessagesTracker.addPending. The offset that is to be said by itself, if any."""
        if signature == self.last:
            return 0
        self.last = signature
        self.shown = self.shown[1:] + [signature if shown else None]
        self.offset += 1
        return self.take_offset() if self.offset > 64 else 0

    def take_offset(self) -> int:
        offset, self.offset = self.offset, 0
        return offset

    def update(self) -> tuple[list, bytes]:
        """generateAndApplyUpdate: the signatures it has seen, and how it says so (LastSeenMessages.Update)."""
        seen = [s for s in self.shown if s is not None]
        bits = sum(1 << i for i, s in enumerate(self.shown) if s is not None)
        return seen, varint(self.take_offset()) + bits.to_bytes(3, "little") + bytes([chat_checksum(seen)])

    def sign(self, content: str, stamp: int, salt: int, seen: list) -> bytes:
        """SignedMessageChain.Encoder.pack"""
        self.index += 1
        return self.key.sign(chat_payload(self.uuid, self.session, self.index - 1, content, stamp, salt, seen), "sha256")


def offline_uuid(name: str) -> str:
    d = bytearray(hashlib.md5(("OfflinePlayer:" + name).encode()).digest())
    d[6] = (d[6] & 0x0F) | 0x30
    d[8] = (d[8] & 0x3F) | 0x80
    return d.hex()


# ----------------------------------------------------------------------------- connection

ENCRYPTION, COMPRESSION = 1, 2          # ConnectionOptionsPacket: what `apply_options` and `login_finished` switch on

# What says where a player is: a server cuts off whoever does it twice in one tick of its own
# (ServerGamePacketListenerImpl.handleMovePlayer, receivedPositionThisTick).
PLACES = {"move_player_pos", "move_player_pos_rot"}
# ...and what says whether it stands: the last byte of each of these, bit 0 (ServerboundMovePlayerPacket.packFlags). So long is each.
MOVES = {"move_player_pos": 25, "move_player_pos_rot": 33, "move_player_rot": 9, "move_player_status_only": 1}
# As far as the first of them in a tick of the server's takes a player that nothing has thrown, from where that tick began
# (handlePlayerPositionChange, "moved too quickly!": a hundred, squared). Who says that it is further off is put back.
FARTHEST = 10.0
BLOCK_PACKETS = {"block_update", "section_blocks_update"}


class Room:
    """The clients of this process on one server, and how its time goes. A server that is run for tests alone ticks when it is asked
    to (tick-on-ping), and what asks for a tick is the number in a `pong`, which by itself means nothing to a server, vanilla's or
    ours (server/asked_ticks.hpp). One goes out behind whatever holds a ping, in the same write: that a ping is there (PING) and, where
    one client is all there are, that all is said that the tick is to read (WORD). Where there are more, each may have something to
    say in the same tick, and so it is whoever waits next, for anything, that says the word. And who waits while no ping is on its
    way waits for something that takes its ticks: those are asked for one after another (TIME). So one tick goes by from a ping to
    its answer, however busy the machine is, and none while a scenario thinks.

    What was said on one connection may be read behind what was said later on another. So whoever said something puts a pong behind it
    before anybody says the word, and the word has the number of all there are in its round: it is none until all have come.

    Where several threads have clients of their own, nobody can say that all is said: nobody asks, and the clock has the time."""
    _all: "dict[tuple, Room]" = {}
    PING, WORD, TIME = 1, 2, 4

    def __init__(self):
        self.clients = weakref.WeakSet()    # (one that a scenario lets go of has hung up)
        self.unsaid = False                 # a ping has gone out since a tick was last asked for
        self.round, self.said = 0, 0        # ...the number of the round, and how many pongs it has
        self.thread, self.threads = None, False

    @staticmethod
    def of(server: tuple) -> "Room":
        room = Room._all.setdefault(server, Room())
        if not room.clients:                # (whoever was here may have gone in the middle of a round, and the server with them)
            room.unsaid, room.said, room.round, room.thread, room.threads = False, 0, room.round + 1 & 0xFFFF, None, False
        me = threading.get_ident()
        room.threads |= room.thread not in (None, me)
        room.thread = me
        return room

    def asks(self, c: "Client") -> bool:
        return c.asks_ticks and c.state == "play" and not self.threads

    def quiet(self) -> bool:
        """No ping is on its way, nor its answer."""
        return not any(c.unanswered for c in self.clients)

    def pong(self, c: "Client", what: int) -> bytes:
        """What `c` puts behind all that it has said: one more of this round, which a word or a wait for time ends."""
        self.said += 1
        number = self.round << 16 | what
        if what & (Room.WORD | Room.TIME):
            number |= self.said << 3
            self.round, self.said = self.round + 1 & 0xFFFF, 0
        return c.frame("pong", struct.pack(">I", number))

    def ask(self, c: "Client", what: int, behind: bytes = b"") -> None:
        """`c` says that, behind what it says in the same write; and if it is the last word, all the others have said theirs."""
        if what & (Room.WORD | Room.TIME):
            for o in self.clients:
                if o.talked and o is not c and self.asks(o):
                    try:
                        o.send_raw(self.pong(o, 0))
                        o.talked = False
                    except OSError:             # (it was put out: what it said last nobody reads)
                        self.said -= 1
        c.send_raw(behind + self.pong(c, what))
        c.talked = False

    def pinged(self, c: "Client", times: int, data: bytes) -> None:
        """`c` sends `data`, in which it pings so often."""
        c.unanswered += times
        if not self.asks(c):
            return c.send_raw(data)
        self.unsaid = len(self.clients) > 1
        self.ask(c, Room.PING if self.unsaid else Room.PING | Room.WORD, data)

    def about_to_wait(self, c: "Client") -> None:
        """`c` has nothing to read; returns when there is something, or its answer is on the way."""
        if self.unsaid:
            self.unsaid = False
            self.ask(c, Room.WORD)
        elif self.quiet():
            patience = c.sock.gettimeout()
            end = time.monotonic() + (1e9 if patience is None else patience)
            pause = 0.001
            while not select.select([c.sock], [], [], max(0.0, min(pause, end - time.monotonic())))[0]:
                if time.monotonic() >= end:
                    raise socket.timeout("timed out")
                self.ask(c, Room.TIME)
                pause = 0.005

    def let_a_tick_pass(self) -> bool:
        """For who waits for what no client is told - a line of the log. False: nobody is there to ask for one."""
        c = next((c for c in self.clients if self.asks(c)), None)
        if c and self.quiet():
            self.ask(c, Room.TIME)
        return c is not None


class Client:
    # What the clients of this process say, counted over all of them; and of each server, how far in that its ticks are over: an
    # answer to a ping goes out as the tick ends that read it, and what anybody had said before that ping was read by then. (Of
    # another connection nearly always, which another thread of the server's may read: this finds what a scenario gets wrong,
    # and proves nothing.)
    _count = itertools.count(1)
    _over: dict[tuple, int] = {}
    asks_ticks = False      # whether the server ticks when it is asked to (Room); run.py's Server.client says so

    # The timeout is how long a server may say nothing before a scenario gives up on it, not how long
    # a step takes: beside thirty other servers and the unit tests a build with sanitizers has stood
    # still for more than five seconds (the first stack with components made the table of every item's
    # own - 0.4 to 0.9 s of such a build with the cores to itself; the server makes it as it starts
    # now), and that failed two full runs in three. A scenario that passes never waits it out.
    def __init__(self, host: str, port: int, timeout: float = 30.0):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf = bytearray()
        self.threshold = -1
        self.enc = self.dec = None
        self.keys: SessionKeys | None = None    # what answer_key() has made, until `apply_options` has them used
        self.state = "handshake"
        # What login() says that it connects to, and what it answers a custom_query with (the channel, what is asked -> the answer's
        # bytes; None: not understood, which is every client's answer). Others than these are a proxy's to say (scenarios/proxy.py).
        self.host = "localhost"
        self.on_query = None
        # A vanilla client says where it is once a tick, and says when that tick is over. This one has no
        # ticks: each place it is sent to is the last word of one - `client_tick_end` goes out behind it, in the
        # same write -, so a scenario may have it walk as fast as it likes. (Not so of a probe's, which
        # says itself when a tick is over, nor of a scenario that is about just this.)
        self.ends_ticks = True
        # Where it last said that it is, in a place or as the answer to a teleport: what it goes on from (go). `leaps`: the
        # scenario means it when it has this one say a place that is further off than a server believes.
        self.feet = None
        self.leaps = False
        # Where the tick of the server's may begin that reads what it says next: the last place that is known to be read
        # (_over), or anywhere it has said that it is since: (when, of _count; the MOVES it had sent by then; the place). The
        # first of them and the last five: of more than five packets in a tick only one counts.
        self._begins: list[tuple] = []
        self._moves = 0
        self._server = (host, port)
        self._room = Room.of(self._server)
        self._room.clients.add(self)
        self.unanswered = 0                    # of its pings
        self.talked = False                    # it has said something that no pong stands behind (Room.ask)
        self._asked: list[int] = []            # when it sent the pings that are not answered yet
        # Whoever says that it is on the ground, where the server's player came down on nothing, is told once more what
        # is under the four corners of its box (ServerGamePacketListenerImpl.forceSendPlayerSupportBlocks, every two
        # hundred ticks at most) - which is nearly anybody whom a scenario puts down somewhere, and nothing the scenario
        # is about: such an update of a block that this client has already is kept here, ((x, y, z), state) in the order
        # it came, and handed to nobody. (Nor is this so of a probe's client.)
        self.told_again: list[tuple] = []
        self._under: dict[tuple, int] = {}     # the blocks under that, as it said that it stands -> the pings sent by then
        self._pings = self._pongs = 0
        self._blocks: dict[tuple, dict] = {}   # block_at(): chunk -> {(x, y, z): state}, as it was told since it has it
        self._block_news: list[tuple] = []     # ...and what of that nobody has asked for yet: (packet, its bytes)
        self.stored = self.deflated = 0  # frame statistics, for assertions about compression
        # What a client knows about the entities around it, kept up to date by recv(): tests that
        # are not about entities never see an entity packet, tests that are look here.
        self.entity_id = None            # the player's own id, from the login packet
        self.entities: dict[int, Entity] = {}
        self.own_data: dict[int, tuple] = {}   # set_entity_data about the player itself
        self.entity_log: list[tuple] = []      # (packet name, entity id, details) in arrival order
        # update_attributes: what the client was last told of its own attributes - {attribute id:
        # (base, [(modifier id, amount, operation)])} - and every such packet as it came (the
        # entity's id, what it named, whether it came in a bundle). Others' are with the entity.
        self.own_attributes: dict[int, tuple] = {}
        self.attribute_log: list[tuple] = []
        self.in_bundle = False
        self._bundled: list[int] = []          # the entities that came in the bundle that is open
        self.vanished: set[int] = set()        # items that were none: this client has taken them away itself (apply_entity_packet)
        self.ignore: set[str] = set()          # play packets recv() skips, for tests with bystanders
        # The player's own menu as the server has described it (InventoryMenu: 46 slots), kept up
        # to date by recv() like the entities. Stacks are (item, count, components) or None.
        self.slots: list = [None] * 46
        self.cursor = None
        self.state_id = 0                      # of the last container packet
        self.held_slot = None                  # from set_held_slot
        self.menu_log: list[tuple] = []        # (packet name, details) in arrival order
        self.registries: dict[str, list] = {}  # what it was told of as it was configured: the names of each, by their numbers
        self.registry_values: dict[str, dict] = {}  # ...and what those are that it has not itself, by their names
        self.sounds: list[tuple] = []          # (sound id, source, (x, y, z), volume, pitch)
        # ...but for what a mob says now and then by itself (Mob.playAmbientSound: a draw a tick), which is here:
        # a scenario that lists the sounds it expects is not asked to expect those.
        self.ambient_sounds: list[tuple] = []
        # ...and what a mob is heard to do as it goes (Entity.playStepSound, playSwimSound), kept apart likewise: whatever
        # is pushed about is heard.
        self.step_sounds: list[tuple] = []
        self.heard: list[tuple] = []           # ...and those of all three in arrival order: what was heard before what
        # What an operator who asked is told of entities (debug_subscription_request): (entity id, subscription id) ->
        # the value it was last told, None for none any more - and every telling, in order.
        self.debug_values: dict = {}
        self.debug_log: list[tuple] = []
        self.entity_sounds: list[tuple] = []   # (sound id, source, entity id, volume, pitch): sound_entity
        # What a hit shows besides: the stars on what was hit (animate: entity id, action - 1 a
        # critical hit, 2 an enchanted one) and particles (level_particles: particle id, place,
        # spread, speeds, count).
        self.animations: list[tuple] = []
        self.particles: list[tuple] = []
        self.particle_items: list[tuple] = []  # of each ITEM particle among them: (item id, count, patch)
        self.particle_blocks: list[int] = []   # of each BLOCK particle among them: the state
        self.particle_trails: list[tuple] = []   # of each TRAIL: (from, to, its colour, the ticks it takes, overrideLimiter, alwaysShow)
        self.particle_crumbs: list[int] = []   # of each BLOCK_CRUMBLE: the state
        self.particle_spells: list[tuple] = []
        # Of each VIBRATION particle: (from where, the block it goes to - or ("entity", its id, how far over its feet) -, in how many ticks)
        self.vibrations: list[tuple] = []
        # Of every particle: (its name, its options as PARTICLE_OPTIONS reads them, overrideLimiter, alwaysShow), beside `particles`.
        self.particle_options: list[tuple] = []
        self.game_events: list[tuple] = []     # (event id, place) of each debug/event of game_events (read_debug_event)
        # The menu a block opened (open_screen), None while only the player's own is there:
        # {"id", "type", "title", "slots", "data"}. Its last 36 slots are the inventory - the
        # very slots 9..44 of self.slots, as in the client, where both menus show one Inventory.
        self.window = None
        # The weather (ClientLevel.rainLevel, thunderLevel), and every game_event about it: (event, param).
        self.rain_level = 0.0
        self.thunder_level = 0.0
        self.weather_log: list[tuple] = []
        # player_info_update with nothing but latencies, which comes every six hundred ticks: {uuid: milliseconds} of each.
        self.latency_log: list[dict] = []
        self.border: dict | None = None
        self.border_log: list[tuple[str, dict]] = []
        # Who is on its locator bar (ClientWaypointManager): {uuid: {"style", "color" (0xRRGGBB, or None), "kind", "at"}} - and each
        # packet as it came: (operation, uuid, style, color, kind, at).
        self.waypoints: dict[str, dict] = {}
        self.waypoint_log: list[tuple] = []
        self.block_events: list[tuple] = []    # ((x, y, z), b0, b1, block id)
        self.highlights: list[tuple] = []      # game_test_highlight_pos: (the block, its place in its test's structure)
        self.test_statuses: list[tuple] = []   # test_instance_block_status: (component, (x, y, z) or None)
        self.level_events: list[tuple] = []    # (type, (x, y, z), data, global)
        # The cracks on the blocks others are mining (ClientLevel.destroyBlockProgress): one
        # block a miner, {entity id: ((x, y, z), stage 0..9)} - and every stage it was told of.
        self.cracks: dict[int, tuple] = {}
        self.crack_log: list[tuple] = []       # (entity id, (x, y, z), stage as it came: 255 = none)
        self.block_entity_data: list[tuple] = []   # ((x, y, z), block entity type, its update tag)
        self.books_opened: list[int] = []      # every open_book: the hand, 0 the main one
        self.sign_editor = None                # ((x, y, z), front): the sign whose editor the server opened last
        self.transient_blocks: list[tuple] = []  # add_transient_block: ((x, y, z), state)
        self.explosions: list[dict] = []
        # The chunks the client holds (ClientChunkCache), kept up to date by recv() like the
        # entities: position -> the chunk as parse_chunk() reads it. A batch is answered as a
        # client answers it (ClientPacketListener.handleChunkBatchFinished), asking for
        # chunks_per_tick more.
        self.chunks = ChunkCache()
        self.heights = {}                      # by a dimension's name: (its lowest y, how many sections), where it is a data pack's
        self.chunk_center = None               # set_chunk_cache_center
        self.chunk_log: list[tuple] = []       # ("center", x, z) | ("batch", [positions]) | ("forget", x, z) in arrival order
        self.chunks_per_tick = 64.0
        self._batch = None
        self._backlog: list[tuple] = []        # packets sync_chunks() read past: recv() hands them out first
        self._pings = 0                        # how many pings wait() has sent, and those it did not stay for the answer of
        self._unanswered: set[bytes] = set()
        self.recipe_sets: dict[str, set] = {}  # update_recipes: property set name -> item ids
        self.permission_level = None           # entity event 24 + level about the player itself
        self.commands = None                   # the last `commands` packet, as parse_commands() returns it
        self.stopped_sounds: list[tuple] = []  # stop_sound: (source or None, sound name or None)
        # What the chat has shown, kept by recv() like the rest: ("system", component, overlay),
        # ("player", {...}) and ("disguised", {...}) in arrival order. chat_index is the client's
        # own count of the player_chat packets it was sent (ClientPacketListener.nextChatIndex):
        # the index it expects the next one to carry.
        # The time as the server has said it (set_time), kept by recv(): the level's count of
        # ticks, and per world clock (its id in minecraft:world_clock) the ticks it stood at, the
        # part of a tick it was into and its rate - as of the packet that last named it. A client
        # runs its clocks on by itself between packets; this is only what it was told.
        self.game_time = None
        self.clocks: dict[int, tuple] = {}
        # How fast the server says it ticks (ticking_state, ticking_step - TickRateManager), kept by
        # recv(): ticks a second, whether it stands still, and the ticks it is to step while it does.
        self.tick_rate = None
        self.tick_frozen = None
        self.tick_steps = None
        self.time_log: list[tuple] = []        # (game time, {clock: (ticks, partial tick, rate)}) in arrival order
        self.maps: dict[int, dict] = {}        # by MapId: what map_item_data has said of each
        self.chat: list[tuple] = []
        self.chat_index = 0
        self.signed = ChatModel()              # what it knows of who signs what they say, and signs itself
        # Its health as the server has said it (set_health), None until it has; the hits it was told
        # of (damage_event: the entity, the damage type's id, who caused it, what hit - ids, None for
        # nobody - and where it came from, or None); the tilt of its view from a blow
        # (hurt_animation); the message of its death screen while it is dead (player_combat_kill),
        # and how often its level was made anew (respawn: what the packet said, each time).
        self.own_velocity = None    # set_entity_motion about the player itself: what a hit made of its velocity
        self.pushes: list[tuple] = []           # add_entity_motion: (whom - itself, or what it steers -, by what), in order
        self._thrown = None         # ...the last about itself, until the explosion behind it comes
        self.health = self.food = self.saturation = None
        self.health_log: list[tuple] = []      # every set_health: (health, food, saturation)
        # The boss bars on its screen, in the order they came (BossHealthOverlay.events): by UUID {name, progress, color,
        # overlay, flags}; and every boss_event, as (operation, UUID, what it said). They outlive a respawn.
        self.bars: dict = {}
        self.bar_log: list[tuple] = []
        # Its experience as the server has said it (set_experience: handleSetExperience ->
        # LocalPlayer.setExperienceValues): (how far into its level, all of it, its level); every such packet.
        self.xp = None
        self.xp_log: list[tuple] = []
        # The effects the client knows of an entity - its own, mostly: a vanilla server tells nobody
        # else's - as handleUpdateMobEffect keeps them: {entity id: {effect id: (amplifier, duration, flags)}},
        # flags 1 ambient, 2 visible, 4 show icon. And every such packet as it came:
        # ("update", entity, effect, amplifier, duration, flags with 8 = blend) / ("remove", entity, effect).
        self.effects: dict[int, dict[int, tuple]] = {}
        self.effect_log: list[tuple] = []
        self.difficulty = None                 # change_difficulty: (id, locked)
        self.cooldowns: list[tuple] = []       # every cooldown: (group, ticks)
        # Every move_vehicle: (x, y, z, yaw, pitch) - what it steers is there, and not where it said (handleMoveVehicle).
        self.vehicle_moves: list[tuple] = []
        # What a command put on its screen (apply_shown_packet): the title and the line under it, as components, None for none; for how
        # many ticks a title comes, stays and goes; the line over the hotbar that was said last - and each packet of those, as (its
        # name, what it said), in the order they came.
        self.title = self.subtitle = self.action_bar = None
        self.title_times = (10, 70, 20)
        self.title_log: list[tuple] = []
        # The shaders its picture goes through (post_effects), None until it was told; and each time it was told.
        self.post_effects: list[str] | None = None
        self.post_effect_log: list[list[str]] = []
        # The dialog that is open: the name of one of the registry, or one as it was written out; None for none. Each show_dialog, and
        # None for each clear_dialog.
        self.dialog = None
        self.dialog_log: list = []
        self.damage_events: list[tuple] = []
        self.fights: list[int] = []            # player_combat_end: how many ticks each fight that is over was long
        self.hurt_from = None
        self.death_message = None
        self.respawns: list[dict] = []
        self.left_behind: set[int] = set()   # the entities of the level before the last `respawn`
        self.dimension = None                # the level's, as the last `respawn` named it (a join: whoever reads `login`)
        self.dimension_type = None           # ...and its type, by the number it was told of; None: whoever read `login` did not say
        # Every play packet's name in the order it came, model's or not, while a scenario keeps a list here:
        # what the order of a burst is asserted by (a change of dimension).
        self.order: list[str] | None = None
        # What is kept of what it did, as it was told (the section "what is kept of what players did" below: what each looks like).
        self.stats: dict[str, int] = {}        # award_stats: "custom/minecraft:jump" -> the last that was said of it
        self.stat_packets: list[dict] = []     # ...and each packet by itself
        # Its advancements: id -> {"parent", "display" (title, description, icon, frame, background, toast, hidden) or None,
        # "requirements", "telemetry", "criteria": {name: whether it is met}}; and each update_advancements: "reset", "added",
        # "removed" (ids), "progress" {id: {criterion: when, in ms, or None}}, "show", "at" {id: (x, y)}.
        self.advancements: dict[str, dict] = {}
        self.advancement_packets: list[dict] = []
        self._advancement_nodes: dict[str, _AdvancementNode] = {}
        self._advancement_progress: dict[str, dict] = {}    # (outlives the advancement: ClientAdvancements.progress)
        self.selected_tab = None               # select_advancements_tab: the last, and each
        self.tab_packets: list = []
        self.toasts: list[tuple] = []          # what slid in at the corner: ("advancement", id), ("recipe", display id)
        # The recipe book: display id -> {"recipe": a display (read_recipe_display), "group", "category", "ingredients", "notify",
        # "highlight"}; each packet about it: {"replace", "added" (display id -> as above), "removed" (display ids)}; per kind (open, filtering).
        self.book: dict[int, dict] = {}
        self.book_packets: list[dict] = []
        self.book_settings: dict[str, tuple] = {}
        self.ghosts: list[tuple] = []          # place_ghost_recipe: (container id, display)
        # The scoreboard: name -> {"title", "render", "format"}; slot -> name; (owner, objective) -> {"value", "display",
        # "format"}; name -> {"title", "prefix", "suffix", "color", "friendly_fire", "see_invisibles", "name_tags",
        # "death_messages" (None: no client is told), "collision", "members"}; each packet of it: (its name, its fields).
        self.objectives: dict[str, dict] = {}
        self.shown_objectives: dict[str, str] = {}
        self.scores: dict[tuple, dict] = {}
        self.teams: dict[str, dict] = {}
        self.score_packets: list[tuple] = []
        self._chat_read = 0                    # recv_pending_chat(): how far self.chat has been handed out

    def close(self) -> None:
        self._room.clients.discard(self)
        self.sock.close()

    # -- raw frames
    def send_raw(self, data: bytes) -> None:
        self.talked = True
        self.sock.sendall(self.enc.update(data) if self.enc else data)

    def frame(self, name: str, payload: bytes = b"") -> bytes:
        body = varint(IDS[self.state]["sb"][name]) + payload
        if self.threshold >= 0:
            if len(body) >= self.threshold:
                body = varint(len(body)) + zlib.compress(body)
            else:
                body = b"\x00" + body
        return varint(len(body)) + body

    def _said(self, name: str, payload: bytes = b"") -> bytes:
        """A packet as it goes out - and behind a place the end of the tick it was said in."""
        self._note_feet(name, payload)
        data = self.frame(name, payload)
        return data + self.frame("client_tick_end") if self.ends_ticks and name in PLACES else data

    def send(self, name: str, payload: bytes = b"") -> None:
        data = self._said(name, payload)
        if name == "ping_request":
            self._room.pinged(self, 1, data)
        else:
            self.send_raw(data)

    def _note_feet(self, name: str, payload: bytes) -> None:
        """What this client says of where it is, for _told_again() - and whether a server will believe it. A step that none
        takes is a mistake in the scenario: said here, and not a page later by whatever comes of a player that was put back.
        (What is no such packet - too short, or with something behind it - says nothing: the server does not read it.)"""
        if name == "ping_request":
            self._pings += 1
            self._asked.append(next(Client._count))
        elif name in MOVES and len(payload) != MOVES[name] or name == "accept_teleportation" and len(payload) < 33:
            pass
        elif name in MOVES:
            place = struct.unpack(">ddd", payload[:24]) if name in PLACES else self.feet
            if payload[-1] & 1 and place and all(abs(v) < 3.2e7 for v in place):
                x, y, z = place                # (26.4: the server has moved it before it looks - and as wide as it stands: 0.6f)
                for px in (x - 0.30000001192092896, x + 0.30000001192092896):
                    for pz in (z - 0.30000001192092896, z + 0.30000001192092896):
                        self._under[(int(px // 1), int((y - 9.999999747378752e-06) // 1), int(pz // 1))] = self._pings
            too_far = self._too_far(place) if name in PLACES else ""
            assert not too_far, too_far
            self._moves += 1
            self._stands_at(place)
        elif name == "accept_teleportation":   # its number, the place, two angles
            self._begins.clear()               # (whoever put it there says that its tick began there: resetPosition)
            self._moves += 1
            self._stands_at(struct.unpack(">ddd", payload[-32:-8]))

    def _stands_at(self, place: tuple | None) -> None:
        self.feet = place if place and all(abs(v) < 3.2e7 for v in place) else None      # (what is no number is no place)
        if self.feet:
            self._begins.append((next(Client._count), self._moves, self.feet))
            if len(self._begins) > 6:
                del self._begins[1]

    def _too_far(self, to: tuple) -> str:
        """Would a server put it back if it said now that it is there - in whichever of its ticks it reads that and what went
        before (phys::too_quick)? What there is to say of it; "": it would not. A game that stands still asks nobody."""
        if self.leaps or self.tick_frozen or not self.ends_ticks:
            return ""
        while len(self._begins) > 1 and self._begins[1][0] < Client._over.get(self._server, 0):
            del self._begins[0]
        for _, moves, begun in self._begins:
            packets = self._moves + 1 - moves
            most = FARTHEST * math.sqrt(packets if packets <= 5 else 1)
            far = math.dist(begun, to)
            if far > most:
                return (f"{to} is {far:.1f} blocks from {begun}, where the server's tick may have begun: with {packets} packet(s) "
                        f"since then it believes {most:.1f}, and puts this one back - Client.go(), or a /tp")
        return ""

    def _told_again(self, name: str, r: Reader) -> bool:
        """What a block update says is noted (block_at). True: of a block under the feet of who has just said that it stands
        - before the answer to a ping it sent behind that - it says what the client has there already."""
        if not self.ends_ticks:
            return False
        news = bytes(r.d[r.i:])
        if name == "block_update" and self._under:
            pos, state = parse_block_update(Reader(news))
            if pos in self._under and state == self.block_at(pos):
                del self._under[pos]
                self.told_again.append((pos, state))
                return True
        self._block_news.append((name, news))
        return False

    def block_at(self, pos: tuple) -> int | None:
        """The state of the block this client has at (x, y, z): its chunk's, or what it was told of since. None: it holds no
        such chunk."""
        for name, what in self._block_news:
            if name == "chunk":
                self._blocks.pop(what, None)
                continue
            told = dict([parse_block_update(Reader(what))]) if name == "block_update" else parse_section_blocks_update(Reader(what))
            for at, state in told.items():
                self._blocks.setdefault((at[0] >> 4, at[2] >> 4), {})[at] = state
        self._block_news.clear()
        x, y, z = pos
        chunk = (x >> 4, z >> 4)
        if chunk not in self.chunks:
            return None
        if pos in self._blocks.get(chunk, {}):
            return self._blocks[chunk][pos]
        low, sections = self.heights.get(self.dimension) or self.told_heights()
        if not 0 <= y - low < sections * 16:
            return BLOCK["kVoidAir"]
        held = self.chunks.of(chunk, sections)
        return chunk_block(held, x & 15, y, z & 15, low)

    def told_heights(self) -> tuple[int, int]:
        """Where the level this client is in begins, and how many sections high it is: as its dimension type says - which this client was told, of a
        data pack's, and has itself of one of the jar's."""
        names = self.registries.get("minecraft:dimension_type", [])
        kind = names[self.dimension_type] if self.dimension_type is not None else self.dimension
        if (told := self.registry_values.get("minecraft:dimension_type", {}).get(kind)) is not None:
            return told["min_y"], told["height"] // 16
        return (0, 16) if kind in ("minecraft:the_nether", "minecraft:the_end") else (-64, 24)

    def rides(self) -> int | None:
        """The entity this client sits on, as it was last told; None: it is on its feet."""
        return next((eid for eid, e in self.entities.items() if self.entity_id in e.passengers), None)

    def send_together(self, *packets: tuple) -> None:
        """Several packets, (name, payload) or (name,), in one write: a server reads them in one
        tick, which separate writes only do nearly always."""
        data = b"".join(self._said(*p) for p in packets)
        if pings := sum(p[0] == "ping_request" for p in packets):
            self._room.pinged(self, pings, data)
        else:
            self.send_raw(data)

    def _fill(self) -> None:
        if self._room.asks(self):
            self._room.about_to_wait(self)
        chunk = self.sock.recv(65536)
        if not chunk:
            self._room.clients.discard(self)
            raise ConnectionError("connection closed by server")
        self.buf += self.dec.update(bytes(chunk)) if self.dec else chunk

    def recv(self) -> tuple[str, Reader]:
        """The next packet that is not about an entity; those are applied to self.entities."""
        while True:
            if self._backlog:
                name, r = self._backlog.pop(0)
                if name in self.ignore:
                    continue
                return name, r
            name, r = self.recv_any()
            if self.state != "play":
                return name, r
            if not self.take(name, r):
                return name, r

    def take(self, name: str, r: Reader) -> bool:
        """The model takes a play packet that is about something it keeps; False: it is the scenario's."""
        if name == "pong_response" and r.d[r.i:r.i + 8] in self._unanswered:
            self._unanswered.remove(r.take(8))      # (the answer to a ping of wait()'s, which had what it waited for before)
        elif name in ENTITY_PACKETS:
            self.apply_entity_packet(name, r)
        elif name in MENU_PACKETS:
            self.apply_menu_packet(name, r)
        elif name in CHUNK_PACKETS:
            self.apply_chunk_packet(name, r)
        elif name in CHAT_PACKETS:
            self.apply_chat_packet(name, r)
        elif name == "set_time":
            self.apply_time_packet(r)
        elif name == "game_event" and r.d[r.i] in WEATHER_EVENTS:
            self.apply_weather_packet(r)
        elif name == "player_info_update" and r.d[r.i] == INITIALIZE_CHAT:
            r.u8()
            self.signed.told_sessions(r)
            r.done()
        elif name == "player_info_update" and r.d[r.i] == UPDATE_LATENCY:
            r.u8()
            self.latency_log.append({r.uuid(): r.varint() for _ in range(r.varint())})
            r.done()
        elif name == "map_item_data":
            self.apply_map_packet(r)
        elif name in TICK_PACKETS:
            self.apply_tick_packet(name, r)
        elif name in BORDER_PACKETS:
            self.apply_border_packet(name, r)
        elif name == "waypoint":
            self.apply_waypoint_packet(r)
        elif name in HEALTH_PACKETS:
            self.apply_health_packet(name, r)
        elif name == "boss_event":
            self.apply_boss_packet(r)
        elif name in RECORD_PACKETS:
            self.apply_record_packet(name, r)
        elif name in SHOWN_PACKETS:
            self.apply_shown_packet(name, r)
        elif name == "move_vehicle":
            self.vehicle_moves.append((r.f64(), r.f64(), r.f64(), r.f32(), r.f32()))
            r.done()
        elif name == "debug/entity_value":
            eid, sub, value = read_debug_entity_value(r)
            r.done()
            self.debug_values[(eid, sub)] = value
            self.debug_log.append((eid, sub, value))
        elif name in BLOCK_PACKETS and self._told_again(name, r):
            pass
        elif name not in self.ignore:
            if name == "player_info_remove":        # (its session goes with it: who comes again has none yet)
                gone = Reader(r.d[r.i:])
                for _ in range(gone.varint()):
                    self.signed.sessions.pop(gone.uuid(), None)
            if name == "pong_response":
                self._pongs += 1
                self._under = {pos: pings for pos, pings in self._under.items() if pings >= self._pongs}
                if self._asked:
                    Client._over[self._server] = max(Client._over.get(self._server, 0), self._asked.pop(0))
            return False
        return True

    def apply_map_packet(self, r: Reader) -> None:
        """handleMapItemData (ClientboundMapItemDataPacket): MapId, the scale, locked, the marks if any - each
        its kind (map_decoration_type), where, which way, a name if it has one - and a rectangle of colours, if
        its width is not 0 (MapItemSavedData.MapPatch: width, height, the corner, the colours behind their count,
        row by row). A map is 128 x 128 colours, none to begin with."""
        number, scale, locked = r.varint(), r.i8(), r.bool()
        m = self.maps.setdefault(number, {"scale": scale, "locked": locked, "marks": None, "colors": bytearray(128 * 128), "packets": 0})
        m["scale"], m["locked"] = scale, locked
        m["packets"] += 1
        if r.bool():
            marks = []
            for _ in range(r.varint()):
                kind, x, y, rot = r.varint(), r.i8(), r.i8(), r.i8()
                marks.append((kind, x, y, rot, r.nbt() if r.bool() else None))
            m["marks"] = marks
        width = r.u8()
        if width:
            height, start_x, start_y = r.u8(), r.u8(), r.u8()
            colors = r.take(r.varint())
            assert len(colors) == width * height and start_x + width <= 128 and start_y + height <= 128, (width, height, start_x, start_y)
            for row in range(height):
                at = start_x + (start_y + row) * 128
                m["colors"][at:at + width] = colors[row * width:(row + 1) * width]
        r.done()

    def apply_health_packet(self, name: str, r: Reader) -> None:
        """handleSetHealth, handleDamageEvent, handleHurtAnimation, handlePlayerCombatKill and
        handleRespawn: the layouts are the jar's (ClientboundSetHealthPacket and the others)."""
        if name == "set_health":
            self.health, self.food, self.saturation = r.f32(), r.varint(), r.f32()
            self.health_log.append((self.health, self.food, self.saturation))
        elif name == "set_experience":      # ClientboundSetExperiencePacket: float progress, VarInt level, VarInt total
            progress, level, total = r.f32(), r.svarint(), r.svarint()
            self.xp = (progress, total, level)      # (as the class has them, and LocalPlayer.setExperienceValues takes them)
            self.xp_log.append(self.xp)
        elif name == "update_mob_effect":   # ClientboundUpdateMobEffectPacket: entity, effect, amplifier, duration, flags
            eid, effect, amplifier, duration, flags = r.varint(), r.varint(), r.varint(), r.svarint(), r.u8()
            assert eid == self.entity_id or eid in self.entities, f"update_mob_effect for unknown entity {eid}"
            assert not flags & ~15, f"update_mob_effect with flags {flags}"
            self.effects.setdefault(eid, {})[effect] = (amplifier, duration, flags & 7)
            self.effect_log.append(("update", eid, effect, amplifier, duration, flags))
        elif name == "remove_mob_effect":   # ClientboundRemoveMobEffectPacket: entity, effect
            eid, effect = r.varint(), r.varint()
            self.effects.get(eid, {}).pop(effect, None)
            self.effect_log.append(("remove", eid, effect))
        elif name == "cooldown":            # handleItemCooldown: Identifier cooldownGroup, VarInt duration (0: over)
            self.cooldowns.append((r.str(), r.varint()))
        elif name == "change_difficulty":   # handleChangeDifficulty: Difficulty.STREAM_CODEC (its id), locked
            self.difficulty = (r.varint(), r.bool())
        elif name == "damage_event":
            eid, kind, cause, direct = r.varint(), r.varint(), r.varint() - 1, r.varint() - 1
            at = (r.f64(), r.f64(), r.f64()) if r.bool() else None
            assert eid == self.entity_id or eid in self.entities, f"damage_event for unknown entity {eid}"
            self.damage_events.append((eid, kind, None if cause < 0 else cause, None if direct < 0 else direct, at))
        elif name == "hurt_animation":
            assert r.varint() == self.entity_id, "hurt_animation is the player's own"
            self.hurt_from = r.f32()
        elif name == "player_combat_kill":
            assert r.varint() == self.entity_id, "player_combat_kill is the player's own"
            self.death_message = r.nbt()
        elif name == "player_combat_end":
            self.fights.append(r.varint())
        elif name == "respawn":
            # CommonPlayerSpawnInfo, then what is kept. The client makes a new level and a new
            # player: it holds no chunk and no entity any more, and none of its own data unless
            # the packet says so (KEEP_ENTITY_DATA 2, KEEP_ATTRIBUTE_MODIFIERS 1).
            info = {"dimension_type": r.varint(), "dimension": r.str(), "game_mode": r.varint(),
                    "previous_game_mode": r.varint() - 1, "flat": r.bool()}
            info["died_at"] = (r.str(), unpack_block_pos(r.u64())) if r.bool() else None
            info["portal_cooldown"], info["sea_level"], info["kept"] = r.varint(), r.varint(), r.u8()
            # A level of another dimension is ticked by another game, which counts for itself: its game time is
            # not held against the one that was left (docs/conventions/dimensions.md, "Where this differs from
            # vanilla": the dimensions' game times part when one falls behind). Within a dimension it never goes back.
            if info["dimension"] != self.dimension:
                self.game_time = None
            self.dimension, self.dimension_type = info["dimension"], info["dimension_type"]
            self.respawns.append(info)
            # What the level it leaves held: of those it may still be told that they are gone (a server that moves
            # it to another dimension says so behind this packet - ChunkMap.removeEntity, in ServerPlayer.teleport),
            # which the vanilla client takes for nothing.
            self.left_behind = set(self.entities) | self.vanished
            self.entities.clear()
            self.vanished.clear()
            self.chunks = ChunkCache()
            self._blocks.clear()
            self._block_news.clear()
            self._under.clear()
            self.feet = None
            self._begins.clear()
            self.chunk_center = None
            self._batch = None
            self.chunk_log.append(("respawn",))
            if not info["kept"] & 2:
                self.own_data = {}
            if not info["kept"] & 1:
                self.own_attributes = {}
            self.effects.clear()            # a new LocalPlayer: the server says again what it has
            self.death_message = None
        r.done()

    def apply_shown_packet(self, name: str, r: Reader) -> None:
        """What a command puts on a client's screen, as ClientPacketListener and ClientCommonPacketListenerImpl take it: Hud.setTitle,
        setSubtitle, setOverlayMessage; setTimes, of which a negative one is passed over; clearTitles, and resetTitleTimes (10, 70, 20);
        LocalPlayer.setActivePostEffects; showDialog, clearDialog."""
        if name == "post_effects":                      # a list of identifiers
            assert self.entity_id is not None, "Cannot set player post effects before the player is created."
            self.post_effects = [r.str() for _ in range(r.varint())]
            self.post_effect_log.append(self.post_effects)
        elif name == "show_dialog":                     # a holder: an id of minecraft:dialog + 1, or 0 and a tag
            holder = r.varint()
            self.dialog = self.told_names("minecraft:dialog", DIALOG_NAMES)[holder - 1] if holder else r.nbt()
            assert holder or isinstance(self.dialog, dict), self.dialog
            self.dialog_log.append(self.dialog)
        elif name == "clear_dialog":
            self.dialog = None
            self.dialog_log.append(None)
        else:
            if name == "set_titles_animation":          # three ints
                said = (r.i32(), r.i32(), r.i32())
                self.title_times = tuple(new if new >= 0 else old for new, old in zip(said, self.title_times))
            elif name == "clear_titles":                # whether the times are what they were at first
                said = r.bool()
                self.title = self.subtitle = None
                self.title_times = (10, 70, 20) if said else self.title_times
            else:                                       # a component
                said = r.nbt()
                setattr(self, {"set_title_text": "title", "set_subtitle_text": "subtitle", "set_action_bar_text": "action_bar"}[name], said)
            self.title_log.append((name, said))
        r.done()

    def apply_boss_packet(self, r: Reader) -> None:
        """handleBossUpdate (ClientboundBossEventPacket): the bar's UUID, the operation, what that one says -
        BossHealthOverlay's Handler, whose bars are a LinkedHashMap: one that is told to change a bar it does not have
        throws, one that is told to remove such a bar does nothing. (A server here tells nobody either.)"""
        bar, op = r.uuid(), r.varint()
        said: dict = {}
        if op in (0, 3):
            said["name"] = r.nbt()
        if op in (0, 2):
            said["progress"] = r.f32()
        if op in (0, 4):
            said["color"], said["overlay"] = BAR_COLORS[r.varint()], BAR_OVERLAYS[r.varint()]
        if op in (0, 5):
            said["flags"] = r.u8()      # 1 darkens the screen, 2 plays music, 4 makes fog
        r.done()
        if op == 0:
            assert bar not in self.bars, f"boss_event adds a bar that is there: {said}"
            self.bars[bar] = said
        else:
            assert bar in self.bars, f"boss_event {BAR_OPERATIONS[op]} of a bar the client does not have"
            if op == 1:
                del self.bars[bar]
            else:
                self.bars[bar] = self.bars[bar] | said
        self.bar_log.append((BAR_OPERATIONS[op], bar, said))

    def apply_tick_packet(self, name: str, r: Reader) -> None:
        """handleTickingState / handleTickingStep: what the client's own TickRateManager is told."""
        if name == "ticking_state":
            self.tick_rate, self.tick_frozen = r.f32(), r.bool()
        else:
            self.tick_steps = r.varint()
        r.done()

    def apply_border_packet(self, name: str, r: Reader) -> None:
        """handleInitializeBorder and the five that say what has changed of it. `border`: as the last of them left it (a client moves
        one that moves by itself: `size` is where it was then); `border_log`: each packet, field by field."""
        if name == "initialize_border":
            self.border = dict(zip(("x", "z", "size", "target", "ticks", "most", "warning_distance", "warning_time"),
                                   (r.f64(), r.f64(), r.f64(), r.f64(), r.varlong(), r.varint(), r.varint(), r.varint())))
            self.border_log.append((name, dict(self.border)))
            r.done()
            return
        assert self.border is not None, f"{name} before initialize_border"
        if name == "set_border_center":
            got = {"x": r.f64(), "z": r.f64()}
        elif name == "set_border_lerp_size":
            got = {"size": r.f64(), "target": r.f64(), "ticks": r.varlong()}
        elif name == "set_border_size":
            size = r.f64()
            got = {"size": size, "target": size, "ticks": 0}
        elif name == "set_border_warning_delay":
            got = {"warning_time": r.varint()}
        else:
            got = {"warning_distance": r.varint()}
        r.done()
        self.border.update(got)
        self.border_log.append((name, got))

    def apply_waypoint_packet(self, r: Reader) -> None:
        """handleWaypoint (ClientboundTrackedWaypointPacket): what to do, whose - a UUID; a name, behind false, no server sends -, the
        icon, and what its kind says. An update of one it does not know is nothing to it, of one it knows it takes the place and not the
        icon, and of one it knows as another kind it complains ("Unsupported Waypoint update operation") and takes nothing."""
        does = WAYPOINT_OPERATIONS[r.varint()]
        assert r.bool(), "a waypoint by a name"
        who, style = r.uuid(), r.str()
        color = int.from_bytes(r.take(3), "big") if r.bool() else None
        kind = WAYPOINT_KINDS[r.varint()]
        at = {"empty": lambda: None, "block": lambda: (r.svarint(), r.svarint(), r.svarint()), "chunk": lambda: (r.svarint(), r.svarint()),
              "azimuth": r.f32}[kind]()
        r.done()
        self.waypoint_log.append((does, who, style, color, kind, at))
        if does == "untrack":
            assert (style, color, kind) == ("minecraft:default", None, "empty"), self.waypoint_log[-1]
            self.waypoints.pop(who, None)
        elif does == "track":
            self.waypoints[who] = {"style": style, "color": color, "kind": kind, "at": at}
        elif who in self.waypoints:
            assert self.waypoints[who]["kind"] == kind, f"an update of a {self.waypoints[who]['kind']}: {self.waypoint_log[-1]}"
            self.waypoints[who]["at"] = at

    def apply_weather_packet(self, r: Reader) -> None:
        """handleGameEvent, of the weather: "it rains" puts the rain at none and "it stopped" at all of it
        (the levels that follow say how much it is); the two levels are taken as they come."""
        event, param = r.u8(), r.f32()
        r.done()
        if event in (START_RAINING, STOP_RAINING):
            assert param == 0.0, (event, param)
            self.rain_level = 0.0 if event == START_RAINING else 1.0
        elif event == RAIN_LEVEL_CHANGE:
            self.rain_level = param
        else:
            self.thunder_level = param
        assert 0.0 <= self.rain_level <= 1.0 and 0.0 <= self.thunder_level <= 1.0, (event, param)
        self.weather_log.append((event, param))

    def apply_time_packet(self, r: Reader) -> None:
        """handleSetTime: the game time, and the clocks the packet has news of."""
        game_time = r.i64()
        clocks = {}
        for _ in range(r.varint()):
            clock = r.varint()
            assert clock not in clocks, "a clock twice in one set_time"
            clocks[clock] = (r.varlong(), r.f32(), r.f32())
        r.done()
        assert self.game_time is None or game_time >= self.game_time, "the game time went back"
        self.game_time = game_time
        self.clocks.update(clocks)
        self.time_log.append((game_time, clocks))

    def apply_chat_packet(self, name: str, r: Reader) -> None:
        """handleSystemChat / handlePlayerChat / handleDisguisedChat, as far as a client checks
        what it is sent before it shows anything."""
        if name == "system_chat":
            self.chat.append(("system", r.nbt(), r.bool()))
        elif name == "disguised_chat":
            self.chat.append(("disguised", {"message": r.nbt(), **read_chat_type(r)}))
        else:
            # A client counts the player_chat packets it gets, from 0; a server that counts
            # otherwise is left at once (multiplayer.disconnect.bad_chat_index).
            index = r.varint()
            assert index == self.chat_index, f"player_chat with global index {index}, the client is at {self.chat_index}"
            self.chat_index += 1
            m = {"sender": r.uuid(), "index": r.varint(), "signature": r.take(256) if r.bool() else None,
                 "content": r.str(), "timestamp": r.i64(), "salt": r.i64()}
            assert len(m["content"].encode("utf-16-le")) // 2 <= 256, "content longer than SignedMessageBody takes"
            seen = r.varint()
            assert seen <= 20, f"{seen} last seen messages"
            m["last_seen"] = [r.take(256) if (packed := r.varint()) == 0 else packed - 1 for _ in range(seen)]
            m["unsigned"] = r.nbt() if r.bool() else None
            mask = r.varint()                  # FilterMask: 0 passes everything
            assert mask == 0, f"filter mask type {mask}"
            m.update(read_chat_type(r))
            self.chat.append(("player", m))
            # handlePlayerChat: the numbers become signatures again ("referenced unrecognized signature id": it leaves), and are
            # moved on; then the message is held against its sender's session, and what was signed is marked as seen.
            own = self.signed
            known = [s if isinstance(s, bytes) else own.numbers[s] for s in m["last_seen"]]
            assert None not in known, f"a signature that this client has no number for: {m['last_seen']}"
            assert all(isinstance(s, int) or s not in own.numbers for s in m["last_seen"]), "a signature in full that it has a number for"
            own.push(list(known), m["signature"])
            trust, counts = own.judge(m, known)
            own.trust.append(trust)
            if own.answers and m["signature"] is not None and counts is not None and (offset := own.processed(m["signature"], counts)):
                self.send("chat_ack", varint(offset))
        r.done()

    def mark_chat_read(self) -> None:
        """Everything in self.chat has been looked at: recv_pending_chat() begins after it."""
        self._chat_read = len(self.chat)

    def told_names(self, registry: str, of_the_jar: list | None = None) -> list:
        """The names of a registry by the numbers this client was told of them in; those of the jar if it was told nothing."""
        return self.registries.get(registry) or of_the_jar or []

    def said(self, since: int = 0) -> list:
        """The system messages in self.chat[since:], without the ones about who came and went."""
        return [m[1] for m in self.chat[since:] if m[0] == "system" and not is_announcement(m[1])]

    def apply_chunk_packet(self, name: str, r: Reader) -> None:
        """What ClientPacketListener does with the packets that bring and take chunks."""
        def signed(v: int) -> int:
            return struct.unpack(">i", struct.pack(">I", v & 0xFFFFFFFF))[0]
        if name == "set_chunk_cache_center":
            self.chunk_center = (signed(r.varint()), signed(r.varint()))
            r.done()
            self.chunk_log.append(("center", *self.chunk_center))
        elif name == "chunk_batch_start":
            r.done()
            assert self._batch is None, "a chunk batch inside a chunk batch"
            self._batch = []
        elif name == "level_chunk_with_light":
            assert self._batch is not None, "a chunk outside a batch"
            pos = struct.unpack(">ii", r.d[r.i:r.i + 8])
            assert pos not in self.chunks, f"chunk {pos} sent twice"
            self.chunks.put(pos, bytes(r.d[r.i:]))
            self._block_news.append(("chunk", pos))
            self._batch.append(pos)
        elif name == "chunk_batch_finished":
            assert self._batch is not None and r.varint() == len(self._batch), "chunk_batch_finished does not count its batch"
            r.done()
            self.chunk_log.append(("batch", self._batch))
            self._batch = None
            self.send("chunk_batch_received", struct.pack(">f", self.chunks_per_tick))
        else:  # forget_level_chunk: a ChunkPos as one long, z in the high half
            packed = r.u64()
            r.done()
            pos = (signed(packed), signed(packed >> 32))
            self.chunks.drop(pos)
            self.chunk_log.append(("forget", *pos))

    def sync_chunks(self, distance: int, center: tuple | None = None, ticks: int = 3000) -> None:
        """Wait until the chunks held are exactly the view (ChunkTrackingView) at this view distance
        around chunk_center - which has to be `center`, if one is given. Whatever else arrives
        meanwhile is kept for recv(), in order."""
        def settled() -> bool:
            return (self.chunk_center is not None and (center is None or self.chunk_center == tuple(center))
                    and set(self.chunks) == view_chunks(*self.chunk_center, distance))
        seen = []
        backlog, self._backlog = self._backlog, []
        try:
            for i in range(ticks):
                if settled():
                    return
                self.send("ping_request", struct.pack(">q", 0xC4000 + i))
                while True:
                    name, r = self.recv()
                    if name == "pong_response" and r.d[r.i:r.i + 8] == struct.pack(">q", 0xC4000 + i):
                        break
                    if name == "keep_alive":
                        self.send("keep_alive", r.take(8))
                    else:
                        seen.append((name, r))
        finally:
            self._backlog = backlog + seen
        want = view_chunks(*self.chunk_center, distance) if self.chunk_center else set()
        raise AssertionError(f"the view never settled around {center or self.chunk_center}: {len(self.chunks)} chunks held, "
                             f"{len(want)} wanted; missing {sorted(want - set(self.chunks))[:8]}, "
                             f"extra {sorted(set(self.chunks) - want)[:8]}")

    def tick_over(self) -> None:
        """Wait until the tick of the server is over that reads what was sent up to now: its answers go out at its end. What
        else arrives is kept for recv(), in order."""
        token = struct.pack(">q", 0x71C0)
        self.send("ping_request", token)
        seen = []
        backlog, self._backlog = self._backlog, []
        try:
            while True:
                name, r = self.recv()
                if name == "pong_response" and r.d[r.i:r.i + 8] == token:
                    return
                if name == "keep_alive":
                    self.send("keep_alive", r.take(8))
                else:
                    seen.append((name, r))
        finally:
            self._backlog = backlog + seen

    def wait(self, name: str, rounds: int = 600, seconds: float = 10.0) -> Reader:
        """The next packet of that name, one that the model takes too - it has by then. Whatever else comes before it that is the
        scenario's is kept for recv(), in order. A server that has answered so many pings, one after another, and for so long,
        without sending it does not mean to (vanilla answers a ping where it is read, beside its ticks: a hundred of them say nothing
        of one); nor does one that answers none for as long as this client waits for anything (its timeout)."""
        for i, (got, r) in enumerate(self._backlog):
            if got == name:
                del self._backlog[i]
                return r
        came: dict[str, int] = {}
        asked, begun = -1, time.monotonic()
        while (asked := asked + 1) < rounds or time.monotonic() - begun < seconds:
            if asked >= 20:
                time.sleep(0.002)
            token = struct.pack(">q", 0x4A17_0000_0000 + self._pings)
            self._pings += 1
            self.send("ping_request", token)
            end = time.monotonic() + (self.sock.gettimeout() or 30.0)
            while True:
                try:
                    got, r = self.recv_any()
                except socket.timeout:
                    got = None
                if got is None or time.monotonic() > end:
                    raise AssertionError(f"waited for {name}, and the server has not answered a ping meanwhile, the {asked + 1}. of this wait; what came: {came or 'nothing'}")
                at = r.i
                if got == "keep_alive" != name:
                    self.send("keep_alive", r.take(8))
                    continue
                taken = self.take(got, r)
                if got == "pong_response" and r.d[at:at + 8] == token:
                    break
                if got == name:
                    r.i = at
                    self._unanswered.add(token)
                    return r
                came[got] = came.get(got, 0) + 1
                if not taken:
                    self._backlog.append((got, r))
        raise AssertionError(f"waited for {name}: {rounds} pings were answered, and it did not come; what came: {came or 'nothing'}")

    # -- what players did: what a client asks and says of it
    def ask_stats(self) -> dict:
        """The statistics screen: client_command REQUEST_STATS, and what the packet holds that answers it - what has changed since
        the last (ServerStatsCounter.sendStats). All of it is in self.stats."""
        self.send("client_command", varint(1))
        self.wait("award_stats", rounds=40)     # (it is answered where it is read)
        return self.stat_packets[-1]

    def advancement_done(self, name: str) -> bool:
        """AdvancementRequirements.test: there are any, and of each list one is met."""
        it = self.advancements[name]
        return bool(it["requirements"]) and all(any(it["criteria"].get(c) for c in one) for one in it["requirements"])

    def _note_progress(self, name: str) -> None:
        """AdvancementProgress.update: what it was told, and every criterion a requirement names, not met if nothing was said of it."""
        it = self.advancements[name]
        told = self._advancement_progress.get(name, {})
        it["criteria"] = {**{c: False for one in it["requirements"] for c in one}, **{c: when is not None for c, when in told.items()}}

    def open_tab(self, name: str) -> None:
        """seen_advancements, OPENED_TAB: the advancements screen shows the tree of this root."""
        self.send("seen_advancements", varint(0) + mc_str(name))

    def close_advancements(self) -> None:
        """seen_advancements, CLOSED_SCREEN."""
        self.send("seen_advancements", varint(1))

    def place_recipe(self, display: int, all: bool = False, container: int | None = None) -> None:
        """place_recipe: a recipe of the book clicked, with shift for `all`, for the menu that is open - its own, if none is."""
        if container is None:
            container = self.window["id"] if self.window else 0
        self.send("place_recipe", varint(container) + varint(display) + struct.pack(">?", all))

    def saw_recipe(self, display: int) -> None:
        """recipe_book_seen_recipe: a highlighted recipe was hovered over, and is highlighted no more (LocalPlayer.removeRecipeHighlight
        - which says so only of one that was; this one says it of any)."""
        if display in self.book:
            self.book = self.book | {display: self.book[display] | {"highlight": False}}
        self.send("recipe_book_seen_recipe", varint(display))

    def set_book(self, kind: str, open: bool, filtering: bool) -> None:
        """recipe_book_change_settings: the book of that kind of menu opened or shut, showing all or only what can be made. (A server
        does not answer: the client knows what it did.)"""
        self.book_settings = self.book_settings | {kind: (open, filtering)}
        self.send("recipe_book_change_settings", varint(RECIPE_BOOKS.index(kind)) + struct.pack(">??", open, filtering))

    def go(self, x: float, y: float, z: float, ground: bool = True) -> None:
        """Go there as fast as a server lets a player (FARTHEST): in one packet - or, if it is further, by steps of nearly as much,
        each in a tick of the server's of its own, and in the air if the way leads up or down. The last is sent like any other
        place, and not waited for."""
        here, to = self.feet, (x, y, z)
        far = math.dist(here, to)
        steps = 1 if far <= FARTHEST or self.leaps or self.tick_frozen else math.ceil(far / (FARTHEST - 0.1))
        for i in range(1, steps + 1):
            place = to if i == steps else tuple(p + (q - p) * i / steps for p, q in zip(here, to))
            if steps > 1 or self._too_far(place):
                self.tick_over()    # (what it said of its place before was another tick's)
            stands = ground and (i == steps or here[1] == y)
            self.send("move_player_pos", struct.pack(">dddB", *place, 1 if stands else 0))

    def ticks(self, n: int) -> None:
        """Let at least n - 1 whole server ticks pass, and receive everything they sent.

        A ping is answered in the tick that reads it, ahead of that tick's entity updates; so
        after the n-th answer everything up to the tick before it has arrived."""
        for i in range(n):
            self.send("ping_request", struct.pack(">q", 0x7E570000 + i))
            assert self.expect("pong_response").i64() == 0x7E570000 + i

    def answer(self, seconds: float = 0.0) -> None:
        """Read what is here already or arrives within `seconds`, as recv() does - the model takes
        what is its own - and keep the rest for recv(), in order; a keep-alive is answered. For a
        scenario that waits for something that is not a packet (a line of the server's log, at the
        end of a long sprint): a client that reads nothing for thirty seconds is timed out."""
        seen = []
        end = time.time() + seconds
        old = self.sock.gettimeout()
        backlog, self._backlog = self._backlog, []
        try:
            while True:
                self.sock.settimeout(max(end - time.time(), 0.0005))
                try:
                    name, r = self.recv()
                except (socket.timeout, BlockingIOError):
                    return
                if name == "keep_alive":
                    self.send("keep_alive", r.take(8))
                else:
                    seen.append((name, r))
        finally:
            self.sock.settimeout(old)
            self._backlog = backlog + seen

    def pump(self, seconds: float = 0.0) -> int:
        """Apply every entity packet that is already here or arrives within `seconds`; answer
        keep-alives; drop the rest. For clients that only watch. Returns the packets read."""
        n = 0
        end = time.time() + seconds
        old = self.sock.gettimeout()
        try:
            while True:
                self.sock.settimeout(max(end - time.time(), 0.0005))
                try:
                    name, r = self.recv_any()
                except (socket.timeout, BlockingIOError):
                    return n
                n += 1
                if name in ENTITY_PACKETS:
                    self.apply_entity_packet(name, r)
                elif name in MENU_PACKETS:
                    self.apply_menu_packet(name, r)
                elif name in CHUNK_PACKETS:
                    self.apply_chunk_packet(name, r)
                elif name in CHAT_PACKETS:
                    self.apply_chat_packet(name, r)
                elif name == "player_info_update" and r.d[r.i] == INITIALIZE_CHAT:
                    r.u8()
                    self.signed.told_sessions(r)
                elif name == "set_time":
                    self.apply_time_packet(r)
                elif name in TICK_PACKETS:
                    self.apply_tick_packet(name, r)
                elif name in BORDER_PACKETS:
                    self.apply_border_packet(name, r)
                elif name == "waypoint":
                    self.apply_waypoint_packet(r)
                elif name in RECORD_PACKETS:
                    self.apply_record_packet(name, r)
                elif name == "keep_alive":
                    self.send("keep_alive", r.take(8))
        finally:
            self.sock.settimeout(old)

    def recv_pending_chat(self) -> list:
        """The system messages that have come since this was last asked - their text components,
        without the ones about who came and went. Block changes and the tab list are passed
        over; whatever else is waiting is an error."""
        self.send("ping_request", struct.pack(">q", 0x5A1D))
        while True:
            name, r = self.recv()
            if name == "pong_response":
                assert r.i64() == 0x5A1D
                said = self.said(self._chat_read)
                self.mark_chat_read()
                return said
            assert name in ("block_update", "section_blocks_update", "light_update", "block_changed_ack", "player_info_update",
                            "player_info_remove"), f"expected only chat, got {name}"

    def recv_any(self) -> tuple[str, Reader]:
        while True:
            length = shift = 0
            n = 0
            complete = False
            while n < len(self.buf) and n < 3:
                b = self.buf[n]
                length |= (b & 0x7F) << shift
                shift += 7
                n += 1
                if not b & 0x80:
                    complete = True
                    break
            if complete and len(self.buf) >= n + length:
                break
            if not complete and n >= 3:
                raise AssertionError("frame length varint longer than 3 bytes")
            self._fill()
        frame = bytes(self.buf[n:n + length])
        del self.buf[:n + length]
        if self.threshold >= 0:
            r = Reader(frame)
            usize = r.varint()
            if usize == 0:
                self.stored += 1
                body = frame[r.i:]
                # A vanilla client takes a stored frame of any size (CompressionDecoder); a vanilla
                # server never sends one that reaches the threshold, and neither does ours - but
                # for player_chat, each recipient's own frame of one message, which it leaves as it is, and for a
                # long recipe book that nobody else has been sent (BookFrames).
                # (...and the chat sessions of everybody, keys and signatures, which do not deflate.)
                assert len(body) < self.threshold or (self.state == "play" and body[0] in (IDS["play"]["cb"]["player_chat"], IDS["play"]["cb"]["recipe_book_add"])) or \
                    body[:2] == bytes((IDS["play"]["cb"]["player_info_update"], INITIALIZE_CHAT)), \
                    f"stored body of {len(body)} bytes >= threshold {self.threshold}"
            else:
                self.deflated += 1
                assert usize >= self.threshold, f"deflated body of {usize} bytes < threshold {self.threshold}"
                body = zlib.decompress(frame[r.i:])
                assert len(body) == usize
        else:
            body = frame
        r = Reader(body)
        pid = r.varint()
        name = NAMES[self.state].get(pid)
        assert name is not None, f"unknown {self.state} packet id {pid:#x}"
        if name == "pong_response" and self.unanswered:
            self.unanswered -= 1
        if self.order is not None and self.state == "play" and name != "waypoint":     # (a bar's come as a tick ends: waypoint_log)
            self.order.append(name)
        return name, r

    def expect(self, name: str) -> Reader:
        got, r = self.recv()
        # A scenario that runs for more than 15 seconds meets a keep-alive on the way: answered,
        # as a client does, unless it is the keep-alive that the scenario is about.
        while got == "keep_alive" and name != "keep_alive" and self.state == "play":
            self.send("keep_alive", r.take(8))
            got, r = self.recv()
        assert got == name, f"expected {self.state}/{name}, got {got}"
        return r

    # -- signed chat
    def begin_chat_session(self, uuid: str, mojang: RsaKey, key: RsaKey | None = None, expires: int | None = None, session: bytes | None = None,
                           signature: bytes | None = None) -> None:
        """chat_session_update, as a client sends it when it has its key: a session of its own, the key, until when it is good, and
        Mojang's signature of that for this player. Whatever it says from here on is signed (say, command)."""
        own = self.signed
        own.uuid, own.key, own.session, own.index = uuid, key or RsaKey(), session or os.urandom(16), 0
        expires = int(time.time() * 1000) + 48 * 3600_000 if expires is None else expires
        if signature is None:
            signature = mojang.sign(bytes.fromhex(uuid) + struct.pack(">q", expires) + own.key.spki, "sha1")
        self.send("chat_session_update", own.session + struct.pack(">q", expires) + varint(len(own.key.spki)) + own.key.spki +
                  varint(len(signature)) + signature)

    def say(self, text: str, stamp: int | None = None, salt: int = 7) -> None:
        """ClientPacketListener.sendChat"""
        stamp = int(time.time() * 1000) if stamp is None else stamp
        seen, update = self.signed.update()
        signature = self.signed.sign(text, stamp, salt, seen) if self.signed.key else None
        self.send("chat", mc_str(text) + struct.pack(">qq", stamp, salt) + (b"\x01" + signature if signature else b"\x00") + update)

    def command(self, line: str, **arguments: str) -> None:
        """ClientPacketListener.sendCommand, of a line whose message arguments are these: each is signed by its name."""
        stamp, salt = int(time.time() * 1000), 9
        seen, update = self.signed.update()
        signatures = {k: self.signed.sign(v, stamp, salt, seen) for k, v in arguments.items()} if self.signed.key else {}
        self.send("chat_command_signed", mc_str(line) + struct.pack(">qq", stamp, salt) + varint(len(signatures)) +
                  b"".join(mc_str(k) + v for k, v in signatures.items()) + update)

    def expect_closed(self) -> None:
        """The server must close the connection; a read timeout is a failure, not a close."""
        try:
            while True:
                self._fill()
        except socket.timeout:
            raise AssertionError("server kept the connection open") from None
        except (ConnectionError, OSError):
            return

    # -- flows
    def handshake(self, intent: int, protocol: int | None = None, host: str = "localhost", port: int = 25565) -> None:
        self.send("intention", varint(META["protocol"] if protocol is None else protocol) + mc_str(host) +
                  struct.pack(">H", port) + varint(intent))
        self.state = {1: "status", 2: "login", 3: "login"}[intent]

    def answer_key(self, name: str, r: Reader) -> dict:
        """The server's `key` answered (ClientHandshakePacketListenerImpl.handleKey): what this client has shown Mojang by then is its "hash".
        Nothing is enciphered yet: the server goes to ask Mojang about the player, and then says so (`apply_options`)."""
        salt, server, server_key, should_auth = r.i64(), r.str(), r.byte_array(), r.bool()
        r.done()
        self.keys = SessionKeys(os.urandom(32), server_key, server, name, salt, META["protocol"], should_auth)
        self.send("key", key_body(self.keys.public, self.keys.signature))
        return {"encrypted": True, "should_authenticate": should_auth, "hash": self.keys.server_id, "server": server, "server_key": server_key,
                "salt": salt}

    def login(self, name: str, online: bool = False) -> dict:
        """Run login up to and including login_acknowledged. Returns the profile the server sent."""
        self.handshake(2, host=self.host)
        self.send("hello", mc_str(name) + bytes(16))
        got, r = self.recv()
        while got == "custom_query":        # (ClientHandshakePacketListenerImpl.handleCustomQuery: its number, and null)
            number, channel = r.varint(), r.str()
            said = self.on_query(channel, r.take(r.remaining())) if self.on_query else None
            self.send("custom_query_answer", varint(number) + (b"\x00" if said is None else b"\x01" + said))
            got, r = self.recv()
        info: dict = {"encrypted": False}
        if got == "key":
            assert online, "server asked for encryption in offline mode"
            info.update(self.answer_key(name, r))
            got, r = self.recv()
            if got == "apply_options":
                options = r.u8()
                r.done()
                assert options == ENCRYPTION, options
                self.apply_options(options, "options_applied")
                got, r = self.recv()
        threshold = None
        if got == "setup_compression":      # (from which size on; nothing is deflated yet)
            threshold = r.varint()
            r.done()
            got, r = self.recv()
        if got == "login_disconnect":
            raise ConnectionRefusedError(r.str())
        assert got == "login_finished", got
        info["uuid"], info["name"] = r.uuid(), r.str()
        info["props"] = []
        for _ in range(r.varint()):
            pname, value = r.str(), r.str()
            info["props"].append((pname, value, r.str() if r.bool() else None))
        info["session_id"] = r.uuid()
        options = r.u8()
        r.done()
        assert options == (0 if threshold is None else COMPRESSION), (options, threshold)
        self.apply_options(options, "login_acknowledged", threshold)
        self.state = "configuration"
        return info

    def apply_options(self, options: int, answer: str, threshold: int | None = None) -> None:
        """What `apply_options` or `login_finished` has switched on (ClientHandshakePacketListenerImpl.applyConnectionOptions): of what is
        read from behind that packet on, and of what is written from behind the answer to it on. Between the two the server says nothing."""
        assert not self.buf, f"the server went on before it had its answer: {bytes(self.buf[:40])}"
        keys, self.keys = self.keys, None if options & ENCRYPTION else self.keys
        if options & ENCRYPTION:
            self.dec = Cfb8(keys.to_client, keys.client_iv, False)
        self.send(answer)
        if options & ENCRYPTION:
            self.enc = Cfb8(keys.to_server, keys.server_iv, True)
        if options & COMPRESSION:
            self.threshold = threshold

    def configure(self, view_distance: int = 10, known_packs: list | None = None, chat: int = 0, introduced: bool = False) -> dict:
        """Run the configuration phase. Returns what the server sent. `chat`: ChatVisiblity - 0
        everything, 1 system messages only, 2 nothing. `introduced`: this client has said already what it is and how it is set up."""
        cfg: dict = {"registries": {}, "values": {}, "tags": None}
        r = self.expect("custom_payload")
        assert r.str() == "minecraft:brand"
        cfg["brand"] = r.str()
        r.done()
        r = self.expect("update_enabled_features")
        cfg["features"] = [r.str() for _ in range(r.varint())]
        r.done()
        r = self.expect("select_known_packs")
        cfg["known_packs"] = [(r.str(), r.str(), r.str()) for _ in range(r.varint())]
        r.done()

        # (ClientHandshakePacketListenerImpl.handleLoginFinished: what it is, which mods it has - none -, how it is set up.)
        if not introduced:
            self.send("custom_payload", mc_str("minecraft:brand") + mc_str("vanilla"))
            self.send("custom_payload", mc_str("minecraft:mod_list") + varint(0))
            self.send("client_information", mc_str("en_us") + struct.pack(">b", view_distance) + varint(chat) + b"\x01" +
                      b"\x7f" + varint(1) + b"\x00\x01" + varint(0))
        packs = cfg["known_packs"] if known_packs is None else known_packs
        self.send("select_known_packs", varint(len(packs)) + b"".join(mc_str(a) + mc_str(b) + mc_str(c) for a, b, c in packs))

        while True:
            got, r = self.recv()
            if got == "registry_data":
                key, entries, values = read_once(_read_registry, r)
                assert key not in cfg["registries"], f"{key} sent twice"
                cfg["registries"][key], cfg["values"][key] = entries, values
                self.registries[key], self.registry_values[key] = entries, values
            elif got == "update_tags":
                cfg["tags"] = self.tags = read_once(read_tags, r)
            elif got == "finish_configuration":
                r.done()
                break
            elif got == "disconnect":       # (words of the server's own are a string, a key of the language file is a compound)
                raise ConnectionRefusedError(r.nbt())
            else:
                raise AssertionError(f"unexpected configuration packet {got}")
        self.send("finish_configuration")
        self.state = "play"
        return cfg


def read_tags(r) -> dict:
    """update_tags (TagNetworkSerialization): of each registry its tags, and of each the ids of what it holds. As a client configures,
    and again in play when the server has read its data packs anew."""
    tags = {}
    for _ in range(r.varint()):
        key = r.str()
        tags[key] = {}
        for _ in range(r.varint()):
            name = r.str()
            tags[key][name] = [r.varint() for _ in range(r.varint())]
    return tags


def _read_registry(r: Reader) -> tuple[str, list, dict]:
    """registry_data: the registry, its entries by name, and what they are - of those that the client has not itself (select_known_packs):
    what a data pack has brought, or has put in the place of one of the jar's."""
    key = r.str()
    entries, values = [], {}
    for _ in range(r.varint()):
        name = r.str()
        assert name not in entries, f"{key}: {name} twice"
        entries.append(name)
        if r.bool():
            values[name] = r.nbt()
    unknown = [name for name in entries if name not in values and not name.startswith("minecraft:")]
    assert not unknown, f"{key}: what {unknown} are nobody has said, and no client has them"
    return key, entries, values


# ----------------------------------------------------------------------------- what is kept of what players did
#
# Statistics, advancements, the recipe book, the scoreboard with its teams: the packets, from their STREAM_CODECs in the jar,
# and what a client makes of them, from its handlers (ClientPacketListener.handleAwardStats, handleUpdateAdvancementsPacket,
# handleSelectAdvancementsTab, handleRecipeBookAdd / Remove / Settings, handlePlaceRecipe, handleAddObjective,
# handleSetDisplayObjective, handleSetScore, handleResetScore, handleSetPlayerTeamPacket; ClientAdvancements, AdvancementTree,
# ClientRecipeBook, Scoreboard). What makes a client throw is an assertion - an objective added twice, somebody taken out of a
# team that is not theirs -, and so is what it only complains of in its log or passes over, where a vanilla server never sends
# it: a score of an objective it was not told of, a team it does not know, progress of an advancement it does not have.
#
# An entry of a registry is spelled out with its namespace ("minecraft:crafting_shaped"); an item is its number, a stack
# (item, count, components) and a component of it a name of COMPONENT, as in read_item().
#
# Each packet makes the model anew instead of changing it: `before = c.scores` stays what it was then, whatever comes after.

# What a command shows (server/commands/shown.hpp), kept by apply_shown_packet().
SHOWN_PACKETS = {"set_title_text", "set_subtitle_text", "set_action_bar_text", "set_titles_animation", "clear_titles", "post_effects",
                 "show_dialog", "clear_dialog"}
DIALOG_NAMES = load_registry("dialog")          # minecraft:dialog, by its ids
RECORD_PACKETS = {"award_stats", "update_advancements", "select_advancements_tab", "recipe_book_add", "recipe_book_remove",
                  "recipe_book_settings", "place_ghost_recipe", "set_objective", "set_display_objective", "set_score",
                  "reset_score", "set_player_team"}
# minecraft:stat_type, by protocol id: a kind, and the names of what it counts.
_ENTITY_TYPE_NAMES = load_names("entities.hpp", "kNames", "proto::gen::entity_type")
_BLOCK_NAMES = load_names("block_tables.hpp", "kBlockNames")
_ITEM_NAMES = ["minecraft:" + name for name in ITEM_INFO]
STAT_TYPES = [(kind, {"mined": _BLOCK_NAMES, "killed": _ENTITY_TYPE_NAMES, "killed_by": _ENTITY_TYPE_NAMES,
                      "custom": ["minecraft:" + name for name in load_names("stats.hpp", "kCustomNames")]}.get(kind, _ITEM_NAMES))
              for kind in load_names("stats.hpp", "kTypeNames")]
# minecraft:slot_display, minecraft:recipe_display and minecraft:recipe_book_category by protocol id (SlotDisplays.bootstrap,
# RecipeDisplays.bootstrap; registries.json of the 26.3 jar).
SLOT_DISPLAYS = ("empty", "any_fuel", "with_any_potion", "only_with_component", "item", "item_stack", "tag", "dyed", "smithing_trim",
                 "with_remainder", "composite")
RECIPE_DISPLAYS = ("crafting_shapeless", "crafting_shaped", "furnace", "stonecutter", "smithing")
RECIPE_BOOK_CATEGORIES = ("crafting_building_blocks", "crafting_redstone", "crafting_equipment", "crafting_misc", "furnace_food",
                          "furnace_blocks", "furnace_misc", "blast_furnace_blocks", "blast_furnace_misc", "smoker_food", "stonecutter",
                          "smithing", "campfire")
NUMBER_FORMATS = ("blank", "styled", "fixed")                       # minecraft:number_format_type
RECIPE_BOOKS = ("crafting", "furnace", "blast_furnace", "smoker")   # RecipeBookType, and the order of RecipeBookSettings
FRAMES = ("task", "challenge", "goal")                              # AdvancementType
RENDER_TYPES = ("integer", "hearts")                                # ObjectiveCriteria.RenderType
TEAM_COLORS = ("black", "dark_blue", "dark_green", "dark_aqua", "dark_red", "dark_purple", "gold", "gray", "dark_gray", "blue",
               "green", "aqua", "red", "light_purple", "yellow", "white")
DISPLAY_SLOTS = ("list", "sidebar", "below_name", *("sidebar.team." + color for color in TEAM_COLORS))
NAME_TAGS = ("always", "never", "hideForOtherTeams", "hideForOwnTeam")      # Team.Visibility
COLLISIONS = ("always", "never", "pushOtherTeams", "pushOwnTeam")           # Team.CollisionRule


def _one_of(r: Reader, names, what: str) -> str:
    """An enum or a registry of few entries, by its id. (An enum's codec takes 0 for what it does not know: nothing that a
    server means.)"""
    v = r.varint()
    assert v < len(names), f"{what} {v} of {len(names)}"
    return names[v]


def read_stats(r: Reader) -> dict:
    """ClientboundAwardStatsPacket: a count of (Stat.STREAM_CODEC: the kind, the number of its value; a VarInt)."""
    out: dict = {}
    for _ in range(r.varint()):
        kind, values = _one_of(r, STAT_TYPES, "statistics of kind")
        name = f"{kind}/{_one_of(r, values, f'a statistic of {kind}')}"
        assert name not in out, f"{name} twice in one packet"
        out[name] = r.svarint()
    return out


def read_slot_display(r: Reader) -> dict:
    """SlotDisplay.STREAM_CODEC: its type, then the type's own - the fields by the names their codecs have."""
    kind = _one_of(r, SLOT_DISPLAYS, "a slot display of type")
    out: dict = {"type": "minecraft:" + kind}
    if kind == "with_any_potion":
        out["contents"] = read_slot_display(r)
    elif kind == "only_with_component":
        out |= {"contents": read_slot_display(r), "component": _COMPONENT_NAME[r.varint()]}
    elif kind == "item":
        out["item"] = r.varint()
    elif kind == "item_stack":
        out["item"] = _template(r)
    elif kind == "tag":
        out["tag"] = _holder_set(r)
    elif kind == "dyed":
        out |= {"dye": read_slot_display(r), "target": read_slot_display(r)}
    elif kind == "smithing_trim":
        out |= {"base": read_slot_display(r), "material": read_slot_display(r)}
        pattern = r.varint()        # (ByteBufCodecs.holder: a pattern spelled out has an asset, a description, whether it is a decal)
        out["pattern"] = load_registry("trim_pattern")[pattern - 1] if pattern else (r.str(), r.nbt(), r.bool())
    elif kind == "with_remainder":
        out |= {"input": read_slot_display(r), "remainder": read_slot_display(r)}
    elif kind == "composite":
        out["contents"] = [read_slot_display(r) for _ in range(r.varint())]
    return out


def read_recipe_display(r: Reader) -> dict:
    """RecipeDisplay.STREAM_CODEC: its type, then the type's own."""
    kind = _one_of(r, RECIPE_DISPLAYS, "a recipe display of type")
    out: dict = {"type": "minecraft:" + kind}
    if kind == "crafting_shapeless":
        out["ingredients"] = [read_slot_display(r) for _ in range(r.varint())]
        slots = ("result", "crafting_station")
    elif kind == "crafting_shaped":
        out |= {"width": r.varint(), "height": r.varint(), "ingredients": [read_slot_display(r) for _ in range(r.varint())]}
        assert len(out["ingredients"]) == out["width"] * out["height"], "\"Invalid shaped recipe display contents\""
        slots = ("result", "crafting_station")
    else:
        slots = {"furnace": ("ingredient", "fuel", "result", "crafting_station"), "stonecutter": ("input", "result", "crafting_station"),
                 "smithing": ("template", "base", "addition", "result", "crafting_station")}[kind]
    for slot in slots:
        out[slot] = read_slot_display(r)
    if kind == "furnace":
        out |= {"duration": r.svarint(), "experience": r.f32()}
    return out


def read_book_entry(r: Reader) -> tuple[int, dict]:
    """ClientboundRecipeBookAddPacket.Entry: RecipeDisplayEntry (the display's number, the display, its group and one as an
    OPTIONAL_VAR_INT, its category, what it takes to make it - Ingredients: "#a tag" or a list of items - if that can be said)
    and a byte of flags."""
    number, display, group = r.varint(), read_recipe_display(r), r.varint()
    out = {"recipe": display, "group": group - 1 if group else None,
           "category": "minecraft:" + _one_of(r, RECIPE_BOOK_CATEGORIES, "a recipe book category"),
           "ingredients": [_holder_set(r) for _ in range(r.varint())] if r.bool() else None}
    flags = r.u8()
    assert flags < 4, f"flags {flags:#x} of a recipe"
    return number, out | {"notify": bool(flags & 1), "highlight": bool(flags & 2)}


def read_advancement(r: Reader) -> tuple[str, dict, tuple]:
    """ClientboundUpdateAdvancementsPacket.PositionedAdvancement: AdvancementHolder (its id, then Advancement.STREAM_CODEC: the
    parent, the display, the requirements, whether a client reports it - no criteria, no rewards) and where it lies, two floats."""
    name = r.str()
    parent = r.str() if r.bool() else None
    display = None
    if r.bool():        # DisplayInfo.fromNetwork
        display = {"title": r.nbt(), "description": r.nbt(), "icon": _template(r), "frame": _one_of(r, FRAMES, "a frame")}
        flags = r.i32()
        assert 0 <= flags < 8, f"flags {flags:#x} of the display of {name}"
        display |= {"background": r.str() if flags & 1 else None, "toast": bool(flags & 2), "hidden": bool(flags & 4)}
    requirements = [[r.str() for _ in range(r.varint())] for _ in range(r.varint())]
    return name, {"parent": parent, "display": display, "requirements": requirements, "telemetry": r.bool()}, (r.f32(), r.f32())


def read_number_format(r: Reader):
    """NumberFormatTypes.OPTIONAL_STREAM_CODEC: None, or its type and the type's own: nothing, a style, a component."""
    if not r.bool():
        return None
    kind = _one_of(r, NUMBER_FORMATS, "a number format of type")
    return {"type": "minecraft:" + kind} | ({} if kind == "blank" else {"style" if kind == "styled" else "value": r.nbt()})


def read_scoreboard_packet(name: str, r: Reader) -> dict:
    """The five packets of the scoreboard, field by field. An objective and a team say first what is done with it, and only
    then - for some of it - what it is."""
    if name == "set_objective":
        out = {"name": r.str(), "method": _one_byte_of(r, ("add", "remove", "change"), "what is done with an objective")}
        if out["method"] != "remove":
            out |= {"title": r.nbt(), "render": _one_of(r, RENDER_TYPES, "a render type"), "format": read_number_format(r)}
    elif name == "set_display_objective":       # (no objective is an empty name: getObjectiveName)
        out = {"slot": _one_of(r, DISPLAY_SLOTS, "a display slot"), "objective": r.str() or None}
    elif name == "set_score":
        out = {"owner": r.str(), "objective": r.str(), "value": r.svarint(), "display": r.nbt() if r.bool() else None,
               "format": read_number_format(r)}
    elif name == "reset_score":                 # (no objective: every score of theirs)
        out = {"owner": r.str(), "objective": r.str() if r.bool() else None}
    else:
        assert name == "set_player_team", name
        out = {"name": r.str(), "method": _one_byte_of(r, ("add", "remove", "change", "join", "leave"), "what is done with a team")}
        if out["method"] in ("add", "change"):  # ClientboundSetPlayerTeamPacket.Parameters
            out |= {"title": r.nbt(), "prefix": r.nbt(), "suffix": r.nbt(), "name_tags": _one_of(r, NAME_TAGS, "a visibility"),
                    "collision": _one_of(r, COLLISIONS, "a collision rule"),
                    "color": _one_of(r, TEAM_COLORS, "a team's colour") if r.bool() else None}
            options = r.u8()
            assert options < 4, f"options {options:#x} of a team"
            out |= {"friendly_fire": bool(options & 1), "see_invisibles": bool(options & 2)}
        if out["method"] in ("add", "join", "leave"):
            out["members"] = [r.str() for _ in range(r.varint())]
    return out


def _one_byte_of(r: Reader, names: tuple, what: str) -> str:
    v = r.u8()
    assert v < len(names), f"{what}: {v}"
    return names[v]


class _AdvancementNode:
    """AdvancementNode: who was added below it since it was added itself."""

    def __init__(self, name: str):
        self.name, self.children = name, []


def _apply_advancements(self: "Client", r: Reader) -> None:
    """ClientAdvancements.update: a reset forgets everything; what is removed goes with all below it; what is added goes in
    behind its parent, in whatever order they came; progress is of what is there then."""
    reset = r.bool()
    added = [read_advancement(r) for _ in range(r.varint())]
    removed = [r.str() for _ in range(r.varint())]
    progress = {}
    for _ in range(r.varint()):
        name = r.str()                          # AdvancementProgress: criterion -> when it was met, in milliseconds, if it was
        progress[name] = {r.str(): r.i64() if r.bool() else None for _ in range(r.varint())}
    show = r.bool()
    self.advancement_packets.append({"reset": reset, "added": [name for name, _, _ in added], "removed": removed, "progress": progress,
                                     "show": show, "at": {name: at for name, _, at in added}})
    nodes = self._advancement_nodes
    self.advancements = {} if reset else {name: dict(it) for name, it in self.advancements.items()}
    if reset:
        nodes.clear()
        self._advancement_progress.clear()

    def forget(node: _AdvancementNode) -> None:
        for child in node.children:
            forget(child)
        nodes.pop(node.name, None)
        self.advancements.pop(node.name, None)

    known = set(nodes)
    assert len(set(removed)) == len(removed), f"removed twice in one packet: {removed}"
    for name in removed:
        assert name in known, f"told to remove {name}, which this client does not have"
        if name in nodes:                       # (else it went with its parent)
            forget(nodes[name])
    waiting = added
    while waiting:
        left = []
        for name, what, at in waiting:
            if what["parent"] is not None and what["parent"] not in nodes:
                left.append((name, what, at))
                continue
            assert name not in nodes, f"{name} added, which this client has already"
            nodes[name] = _AdvancementNode(name)
            if what["parent"] is not None:
                nodes[what["parent"]].children.append(nodes[name])
            self.advancements[name] = what
            self._note_progress(name)
        assert len(left) < len(waiting), f"\"Couldn't load advancements\", whose parents this client does not have: {[name for name, _, _ in left]}"
        waiting = left
    for name, criteria in progress.items():
        assert name in nodes, f"progress for {name}, which this client does not have"
        self._advancement_progress[name] = criteria
        self._note_progress(name)
        display = self.advancements[name]["display"]
        if show and not reset and display and display["toast"] and self.advancement_done(name):
            self.toasts.append(("advancement", name))


def _apply_scoreboard(self: "Client", name: str, p: dict) -> None:
    if name == "set_objective":
        what = {key: p[key] for key in ("title", "render", "format") if key in p}
        if p["method"] == "add":
            assert p["name"] not in self.objectives, f"\"An objective with the name '{p['name']}' already exists!\""
            self.objectives = self.objectives | {p["name"]: what}
            return
        assert p["name"] in self.objectives, f"an objective {p['name']} to {p['method']}, which this client does not have"
        if p["method"] == "change":
            self.objectives = self.objectives | {p["name"]: what}
            return
        # Scoreboard.removeObjective: out of its slots, and every score of it
        self.objectives = {name: it for name, it in self.objectives.items() if name != p["name"]}
        self.shown_objectives = {slot: shown for slot, shown in self.shown_objectives.items() if shown != p["name"]}
        self.scores = {key: score for key, score in self.scores.items() if key[1] != p["name"]}
    elif name == "set_display_objective":
        # (Of an objective this client does not have: nothing is shown there. A vanilla server does send that - one that takes
        # the place of another which is still shown elsewhere is named before it is told of: ServerScoreboard.setDisplayObjective.)
        self.shown_objectives = {slot: shown for slot, shown in self.shown_objectives.items() if slot != p["slot"]}
        if p["objective"] in self.objectives:
            self.shown_objectives[p["slot"]] = p["objective"]
    elif name == "set_score":
        assert p["objective"] in self.objectives, f"a score of {p['owner']} in {p['objective']}, an objective this client does not have"
        self.scores = self.scores | {(p["owner"], p["objective"]): {key: p[key] for key in ("value", "display", "format")}}
    elif name == "reset_score":
        assert p["objective"] is None or p["objective"] in self.objectives, f"{p['owner']} reset in {p['objective']}, an objective this client does not have"
        self.scores = {key: score for key, score in self.scores.items() if key[0] != p["owner"] or p["objective"] not in (None, key[1])}
    else:
        method, team = p["method"], p["name"]
        assert (team in self.teams) == (method != "add"), f"a team {team} to {method}, this client's are {sorted(self.teams)}"
        what = {key: p[key] for key in ("title", "prefix", "suffix", "color", "friendly_fire", "see_invisibles", "name_tags", "collision") if key in p}
        self.teams = {name: {**it, "members": set(it["members"])} for name, it in self.teams.items()}
        if method == "add":
            # (whom a team's deaths are told is said by no packet)
            self.teams[team] = {**what, "death_messages": None, "members": set()}
        elif method == "change":
            self.teams[team] |= what
        elif method == "remove":
            del self.teams[team]
        for member in p.get("members", []):
            if method == "leave":
                assert member in self.teams[team]["members"], f"\"Player is either on another team or not on any team. Cannot remove from team '{team}'.\": {member}"
                self.teams[team]["members"].remove(member)
                continue
            for other in self.teams.values():   # Scoreboard.addPlayerToTeam: out of the one they were in
                other["members"].discard(member)
            self.teams[team]["members"].add(member)


def _apply_record_packet(self: "Client", name: str, r: Reader) -> None:
    if name == "award_stats":
        self.stat_packets.append(read_stats(r))
        self.stats = self.stats | self.stat_packets[-1]
    elif name == "update_advancements":
        _apply_advancements(self, r)
    elif name == "select_advancements_tab":
        self.selected_tab = r.str() if r.bool() else None
        self.tab_packets.append(self.selected_tab)
    elif name == "recipe_book_add":
        entries = [read_book_entry(r) for _ in range(r.varint())]
        replace = r.bool()
        added = dict(entries)
        assert len(added) == len(entries), "a recipe twice in one packet"
        self.book_packets.append({"replace": replace, "added": {number: dict(entry) for number, entry in entries}, "removed": []})
        self.book = {} if replace else dict(self.book)
        for number, entry in entries:           # (what was highlighted stays so: ClientRecipeBook.add leaves that set alone)
            entry["highlight"] |= number in self.book and self.book[number]["highlight"]
            self.book[number] = entry
            if entry["notify"]:                 # RecipeToast.addOrUpdate
                self.toasts.append(("recipe", number))
    elif name == "recipe_book_remove":
        removed = [r.varint() for _ in range(r.varint())]
        self.book_packets.append({"replace": False, "added": {}, "removed": removed})
        self.book = dict(self.book)
        for number in removed:
            assert number in self.book, f"recipe {number} to remove, which this client does not know"
            del self.book[number]
    elif name == "recipe_book_settings":        # RecipeBookSettings.STREAM_CODEC: open, filtering of each kind
        self.book_settings = {kind: (r.bool(), r.bool()) for kind in RECIPE_BOOKS}
    elif name == "place_ghost_recipe":
        self.ghosts.append((r.svarint(), read_recipe_display(r)))
    else:
        packet = read_scoreboard_packet(name, r)
        self.score_packets.append((name, packet))
        _apply_scoreboard(self, name, packet)
    r.done()


Client.apply_record_packet = _apply_record_packet


# ----------------------------------------------------------------------------- entities
#
# The client side of entity tracking, written from the vanilla client's handlers
# (ClientPacketListener.handleAddEntity / handleMoveEntity / handleEntityPositionSync / ...,
# VecDeltaCodec, LpVec3) - not from the server's encoders.

ENTITY_PACKETS = {"bundle_delimiter", "add_entity", "set_entity_link", "remove_entities", "set_entity_data", "update_attributes", "move_entity_pos",
                  "move_entity_pos_rot", "move_entity_rot", "entity_position_sync", "rotate_head", "set_entity_motion", "add_entity_motion",
                  "set_equipment", "take_item_entity", "swing_animation", "entity_event", "teleport_entity",
                  "projectile_power", "set_passengers"}
CHUNK_PACKETS = {"set_chunk_cache_center", "chunk_batch_start", "level_chunk_with_light", "chunk_batch_finished",
                 "forget_level_chunk"}
CHAT_PACKETS = {"system_chat", "player_chat", "disguised_chat"}
TICK_PACKETS = {"ticking_state", "ticking_step"}
BORDER_PACKETS = {"initialize_border", "set_border_center", "set_border_lerp_size", "set_border_size", "set_border_warning_delay",
                  "set_border_warning_distance"}
# ClientboundTrackedWaypointPacket.Operation and TrackedWaypoint.Type, by their ordinals.
WAYPOINT_OPERATIONS = ("track", "untrack", "update")
WAYPOINT_KINDS = ("empty", "block", "chunk", "azimuth")
# ClientboundBossEventPacket.OperationType, BossEvent.BossBarColor and BossBarOverlay, by their ordinals.
BAR_OPERATIONS = ("add", "remove", "progress", "name", "style", "properties")
BAR_COLORS = ("pink", "blue", "red", "green", "yellow", "purple", "white")
BAR_OVERLAYS = ("progress", "notched_6", "notched_10", "notched_12", "notched_20")
# ClientboundGameEventPacket's types that are the weather's - the client's model takes them (recv).
START_RAINING, STOP_RAINING, RAIN_LEVEL_CHANGE, THUNDER_LEVEL_CHANGE = 1, 2, 7, 8
UPDATE_LATENCY = 1 << 4     # ClientboundPlayerInfoUpdatePacket.Action's, alone
INITIALIZE_CHAT = 1 << 1    # ...and this one
WEATHER_EVENTS = (START_RAINING, STOP_RAINING, RAIN_LEVEL_CHANGE, THUNDER_LEVEL_CHANGE)
HEALTH_PACKETS = {"set_health", "set_experience", "update_mob_effect", "remove_mob_effect", "change_difficulty", "cooldown", "damage_event", "hurt_animation", "player_combat_kill", "player_combat_enter", "player_combat_end",
                  "respawn"}


def read_chat_type(r: "Reader") -> dict:
    """ChatType.Bound: the type as a holder (its id in minecraft:chat_type + 1; a type spelled out
    in the packet is nothing a vanilla server sends), the sender's name, a target's if any."""
    holder = r.varint()
    assert holder > 0, "a chat type that is not a registry entry"
    return {"type": holder - 1, "name": r.nbt(), "target": r.nbt() if r.bool() else None}


def is_announcement(component) -> bool:
    """"Steve joined the game", "Steve left the game", "Steve has made the advancement ...": said to everyone, whatever they are
    doing. (A scenario that is about one of them reads Client.chat.)"""
    return isinstance(component, dict) and str(component.get("translate", "")).startswith(("multiplayer.player.", "chat.type.advancement."))


def view_chunks(cx: int, cz: int, distance: int) -> set:
    """ChunkTrackingView.Positioned: the chunks a player at chunk (cx, cz) is shown with this view
    distance - isWithinDistance(..., includeNeighbors = true): a square one chunk wider than the
    distance, with its corners cut."""
    return {(x, z) for x in range(cx - distance - 1, cx + distance + 2) for z in range(cz - distance - 1, cz + distance + 2)
            if max(0, abs(x - cx) - 2) ** 2 + max(0, abs(z - cz) - 2) ** 2 < distance * distance}


class ChunkCache(dict):
    """position -> chunk. A chunk is kept as its packet's bytes and parsed when it is asked for:
    a scenario joins with hundreds of chunks and looks at two."""

    def __init__(self):
        super().__init__()
        self._parsed = {}
        self._lower = {}       # ...and of(): the chunks of a dimension of another height

    def put(self, pos: tuple, packet: bytes) -> None:
        super().__setitem__(pos, packet)
        self._parsed.pop(pos, None)
        self._lower.pop(pos, None)

    def drop(self, pos: tuple) -> None:
        super().pop(pos, None)
        self._parsed.pop(pos, None)
        self._lower.pop(pos, None)

    def of(self, pos: tuple, sections: int) -> dict:
        """The chunk, of a dimension that is so many sections high."""
        if sections == 24:
            return self[pos]
        if pos not in self._lower:
            self._lower[pos] = parse_chunk(Reader(self.raw(pos)), sections)
        assert len(self._lower[pos]["sections"]) == sections, "a client whose dimensions change their heights is another client"
        return self._lower[pos]

    def raw(self, pos: tuple) -> bytes:
        return super().__getitem__(pos)

    def __getitem__(self, pos: tuple) -> dict:
        if pos not in self._parsed:
            self._parsed[pos] = parse_chunk(Reader(super().__getitem__(pos)))
        return self._parsed[pos]

    def values(self):
        return [self[k] for k in self]

    def items(self):
        return [(k, self[k]) for k in self]


SLOT_DISPLAY_ITEM_STACK = 5   # minecraft:slot_display, "minecraft:item_stack" (registries.json of the 26.3 jar)
MENU_PACKETS = {"container_set_content", "container_set_slot", "set_cursor_item", "set_player_inventory", "set_held_slot",
                "sound", "sound_entity", "open_screen", "container_set_data", "container_close", "update_recipes", "block_event", "explode",
                "update_tags",
                "animate", "level_particles",
                "commands", "stop_sound", "level_event", "add_transient_block", "block_entity_data", "open_sign_editor", "open_book",
                 "block_destruction", "test_instance_block_status", "game_test_highlight_pos", "debug/event", "mount_screen_open", "merchant_offers"}
# Slots of the menus a block opens, by menu type (the menu registry): the container's own, then
# the 36 of the inventory. From the constructors of ChestMenu, AbstractFurnaceMenu, CraftingMenu, ShulkerBoxMenu,
# ItemCombinerMenu.
WINDOW_SLOTS = {"kGeneric9x3": 27, "kGeneric9x6": 54, "kFurnace": 3, "kSmoker": 3, "kBlastFurnace": 3, "kCrafting": 10,
                "kHopper": 5, "kGeneric3x3": 9, "kCrafter3x3": 9, "kShulkerBox": 27,
                "kJukebox": 27,         # (JukeboxMenu, a chest over a jukebox: a ChestMenu with a number, the slot its list is at)
                "kAnvil": 3,        # (ItemCombinerMenu: its two slots and the result)
                # StonecutterMenu, LoomMenu, GrindstoneMenu, SmithingMenu, CartographyTableMenu: inputs and a result
                "kStonecutter": 2, "kLoom": 4, "kGrindstone": 3, "kSmithing": 4, "kCartographyTable": 3,
                "kBrewingStand": 5,     # (BrewingStandMenu: three bottles, the reagent, the fuel)
                "kLectern": 1,          # (LecternMenu: the book - and no slots of the inventory: NO_INVENTORY)
                "kBeacon": 1,           # (BeaconMenu: the payment)
                "kMerchant": 3,         # (MerchantMenu: the two payments and the result)
                "kEnchantment": 2}      # (EnchantmentMenu: the item, the lapis)
NO_INVENTORY = {"kLectern"}


# ----------------------------------------------------------------------------- item stacks
#
# ItemStack.OPTIONAL_STREAM_CODEC as a client reads it. A component's value has no length on
# this side of the wire, so reading a stack means knowing the layout of every component in it:
# the readers below are written from the components' StreamCodecs in the jar, one by one.

def _effect_details(r: Reader) -> dict:
    """MobEffectInstance.Details.STREAM_CODEC"""
    d = {"amplifier": r.varint(), "duration": r.svarint(), "ambient": r.bool(), "particles": r.bool(), "icon": r.bool()}
    if r.bool():
        d["hidden"] = _effect_details(r)
    return d


def _potion_contents(r: Reader) -> dict:
    out = {"potion": r.varint() if r.bool() else None, "color": r.i32() if r.bool() else None,
           "effects": [(r.varint(), _effect_details(r)) for _ in range(r.varint())]}
    out["name"] = r.str() if r.bool() else None
    return out


def _firework_explosion(r: Reader) -> dict:
    return {"shape": r.varint(), "colors": [r.i32() for _ in range(r.varint())], "fade": [r.i32() for _ in range(r.varint())],
            "trail": r.bool(), "twinkle": r.bool()}


def _holder_reference(r: Reader) -> int:
    """ByteBufCodecs.holder: id + 1; 0 would be an inline value, which the server never sends."""
    v = r.varint()
    assert v != 0, "an inline holder"
    return v - 1


def _filterable(r: Reader, value):
    """Filterable.streamCodec: (raw, filtered or None)."""
    raw = value(r)
    return (raw, value(r) if r.bool() else None)


def _sign_text(r: Reader) -> dict:
    """SignText.STREAM_CODEC: four lines, perhaps four filtered ones, the dye, the glow."""
    return {"messages": [r.nbt() for _ in range(4)], "filtered": [r.nbt() for _ in range(4)] if r.bool() else None,
            "color": r.varint(), "glowing": r.bool()}


def _written_book(r: Reader) -> dict:
    return {"title": _filterable(r, Reader.str), "author": r.str(), "generation": r.varint(),
            "pages": [_filterable(r, Reader.nbt) for _ in range(r.varint())], "resolved": r.bool()}


def _template(r: Reader) -> tuple:
    """ItemStackTemplate.STREAM_CODEC: the item, the count, and a patch whose values have no length."""
    return (r.varint(), r.svarint(), _read_patch(r))


def _holder_set(r: Reader):
    """ByteBufCodecs.holderSet: 0 and a tag's name, or the number of entries + 1 and their ids."""
    n = r.varint()
    return "#" + r.str() if n == 0 else [r.varint() for _ in range(n - 1)]


def _sound_event(r: Reader):
    """ByteBufCodecs.holder(SOUND_EVENT, DIRECT_STREAM_CODEC): id + 1, or 0, an identifier and an optional range."""
    v = r.varint()
    return v - 1 if v else (r.str(), r.f32() if r.bool() else None)


def _condition(r: Reader):         # KineticWeapon.Condition: for how many ticks, how fast, how fast against the other
    return r.varint(), r.f32(), r.f32()


def _resolvable(value):            # ResolvableInt, ResolvableFloat: a number, or the name of one
    return lambda r: value(r) if r.bool() else r.str()


def _block_predicate(r: Reader) -> tuple:
    """BlockPredicate.STREAM_CODEC: blocks, properties, a part of a tag, components as they are. (Of tests of components there are none here.)"""
    def limit():
        return r.str() if r.bool() else None
    blocks = _holder_set(r) if r.bool() else None
    state = {r.str(): r.str() if r.bool() else (limit(), limit()) for _ in range(r.varint())} if r.bool() else None
    tag = r.nbt() if r.bool() else None
    exact = {}
    for _ in range(r.varint()):
        name = _COMPONENT_NAME[r.varint()]
        exact[name] = COMPONENT_READERS[name](r)
    assert r.varint() == 0, "tests of components"
    return blocks, state, tag, exact


def _optional(r: Reader, value):
    """ByteBufCodecs.optional: a flag, and the value where it is set."""
    return value(r) if r.bool() else None


def _consume_effects(r: Reader) -> list:
    """ConsumeEffect.STREAM_CODEC, a list of them: each its type and what that one has."""
    out = []
    for _ in range(r.varint()):
        kind = CONSUME_EFFECTS[r.varint()]
        out.append((kind, *{"apply_effects": lambda: ([(r.varint(), _effect_details(r)) for _ in range(r.varint())], r.f32()),
                            "remove_effects": lambda: (_holder_set(r),), "clear_all_effects": lambda: (),
                            "teleport_randomly": lambda: (r.f32(), r.bool()), "play_sound": lambda: (_sound_event(r),)}[kind]()))
    return out


# ConsumeEffect.Type, by its id
CONSUME_EFFECTS = ("apply_effects", "remove_effects", "clear_all_effects", "teleport_randomly", "play_sound")


def _profile(r: Reader) -> tuple:
    """ResolvableProfile.STREAM_CODEC: a whole profile or a part of one (a flag says which), then a PlayerSkin.Patch."""
    def properties():
        return [(r.str(), r.str(), r.str() if r.bool() else None) for _ in range(r.varint())]
    if r.bool():
        who = (r.take(16).hex(), r.str(), properties())
    else:
        who = (r.str() if r.bool() else None, r.take(16).hex() if r.bool() else None, properties())
    return (who, [r.str() if r.bool() else None for _ in range(3)], r.bool() if r.bool() else None)


_UNIT = lambda r: True                                        # noqa: E731
_DYE = lambda r: r.varint()                                   # noqa: E731
COMPONENT_READERS = {
    "kMaxStackSize": Reader.varint, "kMaxDamage": Reader.varint, "kDamage": Reader.varint, "kRepairCost": Reader.varint,
    "kOminousBottleAmplifier": Reader.varint, "kMapId": Reader.svarint, "kRarity": Reader.varint,
    "kVillagerFood": Reader.varint,         # (its nutrition)
    "kFood": lambda r: (r.varint(), r.f32(), r.bool()),       # nutrition, saturation, whether it can always be eaten
    # seconds, ItemUseAnimation, its sound if it has one (26.4), crumbs, what it gives
    "kConsumable": lambda r: (r.f32(), r.varint(), _optional(r, _sound_event), r.bool(), _consume_effects(r)),
    "kUseRemainder": _template,
    # the rules - blocks, a speed, whether they drop -, the speed of the rest, what a block wears it by, whether it breaks any in creative mode
    "kTool": lambda r: ([(_holder_set(r), _optional(r, Reader.f32), _optional(r, Reader.bool)) for _ in range(r.varint())], r.f32(), r.varint(), r.bool()),
    "kWeapon": lambda r: (r.varint(), r.f32()),         # what a hit wears it by, the seconds a shield is down for
    "kDamageType": lambda r: r.varint(),
    "kAttackRange": lambda r: tuple(r.f32() for _ in range(6)),         # least, most, a creative player's two, the margin, a mob's share
    "kPiercingWeapon": lambda r: (r.bool(), r.bool(), _optional(r, _sound_event), _optional(r, _sound_event)),  # throws back, off a mount, its sounds
    # the ticks before the same one is touched again and before anybody is, three conditions, held forward, worth of a speed, its sounds
    "kKineticWeapon": lambda r: (r.varint(), r.varint(), _optional(r, _condition), _optional(r, _condition), _optional(r, _condition), r.f32(), r.f32(),
                                 _optional(r, _sound_event), _optional(r, _sound_event)),
    # the seconds till it blocks, how long it is down for, the reductions - an angle, of which damage, two numbers -, what that wears, what goes by it, its sounds
    "kBlocksAttacks": lambda r: (r.f32(), r.f32(), [(r.f32(), _optional(r, _holder_set), r.f32(), r.f32()) for _ in range(r.varint())], (r.f32(), r.f32(), r.f32()),
                                 _optional(r, _holder_set), _optional(r, _sound_event), _optional(r, _sound_event)),
    "kDeathProtection": _consume_effects,
    "kRepairable": _holder_set,
    "kMobVisibility": lambda r: (_holder_set(r), r.f32()),
    "kUseEffects": lambda r: (r.bool(), r.bool(), r.f32()),             # whether its user sprints, is heard, and how fast it goes
    "kAttackAnimation": lambda r: (r.varint(), r.varint()),             # none, a whack or a stab, for so many ticks
    "kInteractAnimation": lambda r: (r.varint(), r.varint()),
    "kCompostable": _resolvable(Reader.i32),
    "kCookingFuel": lambda r: (_resolvable(Reader.i32)(r), _resolvable(Reader.f32)(r)),
    "kBrewingFuel": lambda r: (_resolvable(Reader.i32)(r), _resolvable(Reader.f32)(r)),
    "kCanBreak": lambda r: [_block_predicate(r) for _ in range(r.varint())],
    "kCanPlaceOn": lambda r: [_block_predicate(r) for _ in range(r.varint())],
    "kBlockTransformer": lambda r: r.varint(),
    "kDamageResistant": _holder_set,
    "kUseCooldown": lambda r: (r.f32(), _optional(r, Reader.str)),      # the seconds, and the group it shares them with
    # the slot's id, how it sounds - if it does (26.4) -, how it looks, what is before one's eyes, whom it is made for; five yes or no; how it
    # sounds shorn off, if it does
    "kEquippable": lambda r: (r.varint(), _optional(r, _sound_event), _optional(r, Reader.str), _optional(r, Reader.str), _optional(r, _holder_set),
                              tuple(r.bool() for _ in range(5)), _optional(r, _sound_event)),
    "kUnbreakable": _UNIT, "kGlider": _UNIT, "kWaxed": _UNIT,
    "kEnchantmentGlintOverride": Reader.bool, "kMinimumAttackCharge": Reader.f32, "kPotionDurationScale": Reader.f32,
    "kDyedColor": Reader.i32,
    "kDye": _DYE, "kBaseColor": _DYE, "kWolfCollar": _DYE, "kCatCollar": _DYE, "kSheepColor": _DYE, "kShulkerColor": _DYE,
    "kTropicalFishBaseColor": _DYE, "kTropicalFishPatternColor": _DYE, "kCushionColor": _DYE,
    "kItemModel": Reader.str, "kTooltipStyle": Reader.str, "kNoteBlockSound": Reader.str,
    "kEnchantments": lambda r: {r.varint(): r.varint() for _ in range(r.varint())},
    "kStoredEnchantments": lambda r: {r.varint(): r.varint() for _ in range(r.varint())},
    # whether its lines are broken (26.4: split_lines), whether there is none at all, what is left out of it
    "kTooltipDisplay": lambda r: (r.bool(), r.bool(), [r.varint() for _ in range(r.varint())]),
    "kPotionContents": _potion_contents,
    "kSuspiciousStewEffects": lambda r: [(r.varint(), r.svarint()) for _ in range(r.varint())],
    "kFireworkExplosion": _firework_explosion,
    "kFireworks": lambda r: (r.varint(), [_firework_explosion(r) for _ in range(r.varint())]),
    "kInstrument": _holder_reference, "kPaintingVariant": _holder_reference, "kJukeboxPlayable": _holder_reference,
    "kBannerPatterns": lambda r: [(_holder_reference(r), r.varint()) for _ in range(r.varint())],
    "kBlockState": lambda r: {r.str(): r.str() for _ in range(r.varint())},
    # Text and NBT: a text component is a tag (ComponentSerialization.STREAM_CODEC), read here as
    # the tag it is - what it means is the client's business, what it is on the wire is the test's.
    "kCustomName": Reader.nbt, "kItemName": Reader.nbt,
    "kLore": lambda r: [r.nbt() for _ in range(r.varint())],
    "kCustomData": Reader.nbt, "kBucketEntityData": Reader.nbt,
    "kEntityData": lambda r: (r.varint(), r.nbt()), "kBlockEntityData": lambda r: (r.varint(), r.nbt()),
    "kWritableBookContent": lambda r: [_filterable(r, Reader.str) for _ in range(r.varint())],
    "kWrittenBookContent": _written_book,
    "kSignTextFront": _sign_text, "kSignTextBack": _sign_text,
    # Stacks in stacks.
    "kContainer": lambda r: [_template(r) if r.bool() else None for _ in range(r.varint())],
    "kBundleContents": lambda r: [_template(r) for _ in range(r.varint())],
    "kChargedProjectiles": lambda r: [_template(r) for _ in range(r.varint())],
    "kSulfurCubeContent": _template,
    "kPotDecorations": lambda r: [_template(r) if r.bool() else None for _ in range(4)],
    "kBees": lambda r: [(r.varint(), r.nbt(), r.varint(), r.varint()) for _ in range(r.varint())],
    # What a mob is: an id of a registry (holderRegistry) or of an enum (idMapper).
    **{name: Reader.varint for name in (
        "kVillagerVariant", "kWolfVariant", "kWolfSoundVariant", "kFoxVariant", "kSalmonSize", "kParrotVariant",
        "kTropicalFishPattern", "kMooshroomVariant", "kRabbitVariant", "kPigVariant", "kPigSoundVariant", "kCowVariant",
        "kCowSoundVariant", "kChickenVariant", "kChickenSoundVariant", "kZombieNautilusVariant", "kFrogVariant",
        "kHorseVariant", "kLlamaVariant", "kAxolotlVariant", "kCatVariant", "kCatSoundVariant", "kProvidesPotteryPattern",
        "kMapPostProcessing")},
    "kAdditionalTradeCost": Reader.svarint, "kCreativeSlotLock": _UNIT,
    "kCustomModelData": lambda r: ([r.f32() for _ in range(r.varint())], [r.bool() for _ in range(r.varint())],
                                   [r.str() for _ in range(r.varint())], [r.i32() for _ in range(r.varint())]),
    # ItemAttributeModifiers: attribute, id, amount, operation, EquipmentSlotGroup, Display (2: a text behind it)
    "kAttributeModifiers": lambda r: [(r.varint(), r.str(), r.f64(), r.varint(), r.varint(), r.nbt() if r.varint() == 2 else None)
                                      for _ in range(r.varint())],
    "kTrim": lambda r: (_holder_reference(r), _holder_reference(r)), "kProvidesTrimMaterial": _holder_reference,
    "kProvidesBannerPatterns": _holder_set,
    "kLodestoneTracker": lambda r: ((r.str(), r.i64()) if r.bool() else None, r.bool()),
    "kBreakSound": _sound_event, "kProfile": _profile, "kLock": Reader.nbt,
    # What has no StreamCodec travels as the tag its Codec writes.
    "kIntangibleProjectile": Reader.nbt, "kMapDecorations": Reader.nbt, "kDebugStickState": Reader.nbt,
    "kRecipes": Reader.nbt, "kContainerLoot": Reader.nbt, "kDispenseBehavior": Reader.nbt,
}
_COMPONENT_NAME = {v: k for k, v in COMPONENT.items() if k != "kCount"}


def read_item(r: Reader):
    """None for an empty stack, else (item id, count, components): {name: value}, None = removed."""
    count = r.varint()
    if count == 0:
        return None
    item = r.varint()
    return (item, count, _read_patch(r))


def _read_patch(r: Reader) -> dict:
    """DataComponentPatch.STREAM_CODEC: {name: value}, None = removed."""
    added, removed = r.varint(), r.varint()
    comps: dict = {}
    for _ in range(added):
        name = _COMPONENT_NAME[r.varint()]
        assert name in COMPONENT_READERS, f"component {name} is not known to the test client"
        assert name not in comps, f"component {name} twice in one stack"
        comps[name] = COMPONENT_READERS[name](r)
    for _ in range(removed):
        name = _COMPONENT_NAME[r.varint()]
        assert name not in comps, f"component {name} both set and removed"
        comps[name] = None
    return comps


def _item_cost(r: Reader) -> tuple:
    """ItemCost.STREAM_CODEC: the item, how many, and the components it has to have (DataComponentExactPredicate: a list of typed
    components, each its type and its value)."""
    item, count = r.varint(), r.varint()
    wanted: dict = {}
    for _ in range(r.varint()):
        name = _COMPONENT_NAME[r.varint()]
        assert name in COMPONENT_READERS and name not in wanted, name
        wanted[name] = COMPONENT_READERS[name](r)
    return (item, count, wanted)


def _merchant_offer(r: Reader) -> dict:
    """MerchantOffer.createFromStream."""
    offer = {"a": _item_cost(r), "result": read_item(r), "b": _item_cost(r) if r.bool() else None, "out": r.bool()}
    offer |= {"uses": r.i32(), "max": r.i32(), "xp": r.i32(), "special": r.i32()}
    return offer | {"multiplier": r.f32(), "demand": r.i32()}


def _read_recipes(r: Reader) -> tuple[dict, list]:
    """update_recipes: what may be laid into which slot, by the slot's name, and what a stonecutter makes."""
    sets = {}
    for _ in range(r.varint()):
        key = r.str()
        sets[key] = {r.varint() for _ in range(r.varint())}
    # SelectableRecipe.SingleInputSet.noRecipeCodec: a list of (Ingredient.CONTENTS_STREAM_CODEC - a HolderSet
    # of items -, SlotDisplay.STREAM_CODEC - the type's id in minecraft:slot_display, then the type's own).
    # StonecutterRecipe.resultDisplay is an ItemStackSlotDisplay: ItemStackTemplate.STREAM_CODEC - the item,
    # the count, a DataComponentPatch.
    cuts = []
    for _ in range(r.varint()):
        ingredient = _holder_set(r)
        display = r.varint()
        assert display == SLOT_DISPLAY_ITEM_STACK, f"slot display {display} is not known to the test client"
        cuts.append((ingredient, (r.varint(), r.varint(), _read_patch(r))))
    return sets, cuts


def read_explosion(r: Reader) -> dict:
    """ClientboundExplodePacket (26.4): the centre, the radius, how many blocks it took, its cloud and its sound - None for either there is
    not -, and the particles of the blocks, (which, scaling, speed, weight) each. ParticleTypes.STREAM_CODEC has the options of a type behind
    its id: `options`, where any has some. The sound: a holder, the id and one, or nought and the event written out."""
    e = {"center": (r.f64(), r.f64(), r.f64()), "radius": r.f32(), "blocks": r.i32()}

    def particle() -> int:
        which = r.varint()
        if PARTICLE_NAMES[which] in PARTICLE_OPTIONS:
            e.setdefault("options", []).append((PARTICLE_NAMES[which], PARTICLE_OPTIONS[PARTICLE_NAMES[which]](r)))
        return which
    e["particle"] = particle() if r.bool() else None
    e["sound"] = _optional(r, _sound_event)
    e["block_particles"] = [(particle(), r.f32(), r.f32(), r.varint()) for _ in range(r.varint())]
    return e


def _read_sound(r: Reader):
    """Holder<SoundEvent>: a registry id + 1, or 0 and the event itself (its name, and a range if it has a fixed one) - then the sound is
    listed by its name, or by (name, range)."""
    holder = r.varint()
    if holder:
        return holder - 1
    sound = r.str()
    return (sound, r.f32()) if r.bool() else sound


def _apply_menu_packet(self: "Client", name: str, r: Reader) -> None:
    """ClientPacketListener.handleContainerContent / handleContainerSetSlot / handleSetCursorItem /
    handleSetPlayerInventory / handleSetHeldSlot / handleOpenScreen / handleContainerSetData /
    handleContainerClose, for the player's own menu (container id 0) and the one a block opened;
    and the packets about the world around a menu: handleBlockEvent, handleExplosion,
    handleUpdateRecipes, handleSoundEvent."""
    def window_slot(slot: int, stack) -> None:
        w = self.window
        w["slots"][slot] = stack
        if slot >= w["base"]:  # the inventory part: one Inventory behind both menus
            self.slots[9 + slot - w["base"]] = stack

    def own_slot(slot: int, stack) -> None:
        self.slots[slot] = stack
        if self.window and 9 <= slot < 45 and self.window["type"] not in NO_INVENTORY:
            self.window["slots"][self.window["base"] + slot - 9] = stack

    if name == "container_set_content":
        cid, state = r.varint(), r.varint()
        items = [read_item(r) for _ in range(r.varint())]
        carried = read_item(r)
        if cid == 0:
            assert len(items) == 46, len(items)
            for slot, stack in enumerate(items):
                own_slot(slot, stack)
        else:
            assert self.window and cid == self.window["id"] and len(items) == len(self.window["slots"]), (cid, len(items))
            for slot, stack in enumerate(items):
                window_slot(slot, stack)
        self.cursor, self.state_id = carried, state
        self.menu_log.append((name, state))
    elif name == "container_set_slot":
        cid, state, slot = r.varint(), r.varint(), r.i16()
        stack = read_item(r)
        if cid == 0:
            assert 0 <= slot < 46, slot
            own_slot(slot, stack)
        else:
            assert self.window and cid == self.window["id"] and 0 <= slot < len(self.window["slots"]), (cid, slot)
            window_slot(slot, stack)
        self.state_id = state
        self.menu_log.append((name, slot, stack))
    elif name == "set_cursor_item":
        self.cursor = read_item(r)
        self.menu_log.append((name, self.cursor))
    elif name == "set_player_inventory":
        index = r.varint()
        stack = read_item(r)
        # Inventory index -> menu slot: 0..8 hotbar, 9..35 as is, 36..39 feet..head, 40 off hand.
        slot = 36 + index if index < 9 else index if index < 36 else 8 - (index - 36) if index < 40 else 45
        assert index <= 40, index
        own_slot(slot, stack)
        self.menu_log.append((name, index, stack))
    elif name == "set_held_slot":
        self.held_slot = r.varint()
        self.menu_log.append((name, self.held_slot))
    elif name == "open_screen":
        cid, kind = r.varint(), r.varint()
        title = r.nbt()
        types = {v: k for k, v in MENUS.items()}
        assert 1 <= cid <= 100 and types.get(kind) in WINDOW_SLOTS, (cid, kind)
        base = WINDOW_SLOTS[types[kind]]
        # A new AbstractContainerMenu on the client: empty slots over the one inventory.
        # (CrafterMenu: a slot more, behind the inventory's - what its nine make.)
        self.window = {"id": cid, "type": types[kind], "title": title, "base": base, "data": {},
                       "slots": [None] * base + self.slots[9:45] * (types[kind] not in NO_INVENTORY) +
                       [None] * (types[kind] == "kCrafter3x3")}
        self.menu_log.append((name, cid, types[kind], title))
    elif name == "merchant_offers":
        # ClientboundMerchantOffersPacket; ClientPacketListener.handleMerchantOffers: for the menu that is open, or for nobody.
        cid = r.varint()
        offers = [_merchant_offer(r) for _ in range(r.varint())]
        level, xp, progress, restocks = r.varint(), r.varint(), r.bool(), r.bool()
        if self.window and cid == self.window["id"]:
            assert self.window["type"] == "kMerchant", self.window["type"]
            self.window["trades"] = {"offers": offers, "level": level, "xp": xp, "progress": progress, "restocks": restocks}
        self.menu_log.append((name, cid, len(offers)))
    elif name == "mount_screen_open":
        # ClientboundMountScreenOpenPacket: the container's id, how many columns of three its chest has, and the mount as an int
        # of four bytes. HorseInventoryMenu: the saddle, the armour, the chest, then the inventory.
        cid, columns, mount = r.varint(), r.varint(), r.i32()
        assert 1 <= cid <= 100 and mount in self.entities, (cid, mount)
        base = 2 + 3 * columns
        self.window = {"id": cid, "type": "mount", "title": None, "base": base, "data": {}, "mount": mount, "columns": columns,
                       "slots": [None] * base + self.slots[9:45]}
        self.menu_log.append((name, cid, columns, mount))
    elif name == "container_set_data":
        cid, index, value = r.varint(), r.i16(), r.i16()
        # ClientPacketListener.handleContainerSetData: for the menu that is open, or for nobody -
        # what a burning furnace said last may still be on its way when its screen is closed.
        if self.window and cid == self.window["id"]:
            self.window["data"][index] = value
            self.menu_log.append((name, index, value))
    elif name == "container_close":
        cid = r.varint()
        assert self.window and cid == self.window["id"], (cid, self.window)
        self.window = None
        self.menu_log.append((name, cid))
    elif name == "update_tags":     # ClientCommonPacketListenerImpl.handleUpdateTags
        self.tags = read_tags(r)
    elif name == "update_recipes":
        self.recipe_sets, self.stonecutter_list = read_once(_read_recipes, r)
        self.stonecutter_recipes = len(self.stonecutter_list)
    elif name == "block_event":
        pos = unpack_block_pos(r.u64())
        self.block_events.append((pos, r.u8(), r.u8(), r.varint()))
    elif name == "test_instance_block_status":   # ComponentSerialization.STREAM_CODEC, optional Vec3i (three VarInts)
        status = r.nbt()
        self.test_statuses.append((status, (r.varint(), r.varint(), r.varint()) if r.bool() else None))
    elif name == "game_test_highlight_pos":      # ClientboundGameTestHighlightPosPacket: two BlockPos
        self.highlights.append((unpack_block_pos(r.u64()), unpack_block_pos(r.u64())))
    elif name == "level_event":   # ClientboundLevelEventPacket: int type, BlockPos, int data, boolean globalEvent
        kind = r.i32()
        self.level_events.append((kind, unpack_block_pos(r.u64()), r.i32(), r.bool()))
    elif name == "block_destruction":   # ClientboundBlockDestructionPacket: VarInt id, BlockPos, unsigned byte progress
        eid = r.varint()
        pos = unpack_block_pos(r.u64())
        stage = r.u8()
        assert eid != self.entity_id, "a miner is shown its own cracks: its client draws them by itself"
        self.crack_log.append((eid, pos, stage))
        if stage < 10:     # ClientLevel.destroyBlockProgress: 0..9 are cracks, anything else takes them away
            self.cracks[eid] = (pos, stage)
        else:
            self.cracks.pop(eid, None)
    elif name == "block_entity_data":   # ClientboundBlockEntityDataPacket: BlockPos, the block entity's type, its update tag
        pos = unpack_block_pos(r.u64())
        kind = r.varint()
        self.block_entity_data.append((pos, kind, r.nbt()))
    elif name == "open_sign_editor":    # ClientboundOpenSignEditorPacket: BlockPos, SignTextSlot (0 back, 1 front)
        pos = unpack_block_pos(r.u64())
        self.sign_editor = (pos, r.varint() == 1)
    elif name == "open_book":           # ClientboundOpenBookPacket: InteractionHand
        self.books_opened.append(r.varint())
    elif name == "add_transient_block":   # ClientboundAddTransientBlockPacket: BlockPos, the state's id
        pos = unpack_block_pos(r.u64())
        self.transient_blocks.append((pos, r.varint()))
    elif name == "explode":
        # (What it throws the player by is an add_entity_motion in front of it since 26.4: listed here as `knockback`, None if there was none.)
        e = read_explosion(r)
        e["knockback"], self._thrown = self._thrown, None
        self.explosions.append(e)
    elif name == "debug/event":
        self.game_events.append(read_debug_event(r))
    elif name == "animate":   # ClientboundAnimatePacket: writeVarInt(id), writeByte(action)
        self.animations.append((r.varint(), r.u8()))
        r.done()
    elif name == "level_particles":
        # ClientboundLevelParticlesPacket (26.x): the particle (its id; the ones a hit makes have no
        # options), overrideLimiter, alwaysShow, the place as doubles, the spread and the three
        # speeds as floats, the count as a VarInt, the RandomizationType's id.
        # (Behind the id the options of its type, PARTICLE_OPTIONS; those of some are listed beside the particles, each by itself.)
        particle = r.varint()
        kind = PARTICLE_NAMES[particle]
        options = PARTICLE_OPTIONS[kind](r) if kind in PARTICLE_OPTIONS else ()
        if kind == "minecraft:item":
            self.particle_items.append(options)
        if kind == "minecraft:block":
            self.particle_blocks.append(options)
        if kind == "minecraft:block_crumble":
            self.particle_crumbs.append(options)
        trail = options if kind == "minecraft:trail" else None
        way = options if kind == "minecraft:vibration" else None
        if kind in ("minecraft:effect", "minecraft:instant_effect"):
            self.particle_spells.append(options)
        shown = (r.bool(), r.bool())
        self.particle_options.append((kind, options, *shown))
        self.particles.append((particle, (r.f64(), r.f64(), r.f64()), (r.f32(), r.f32(), r.f32()),
                               (r.f32(), r.f32(), r.f32()), r.varint()))
        if trail:
            self.particle_trails.append((self.particles[-1][1], *trail, *shown))
        if way:
            self.vibrations.append((self.particles[-1][1], *way))
        assert r.varint() < 3, "a RandomizationType there is none of"
        r.done()
    elif name == "sound":
        sound = _read_sound(r)
        heard = (sound, r.varint(), (r.i32() / 8, r.i32() / 8, r.i32() / 8), r.f32(), r.f32())
        (self.ambient_sounds if sound in AMBIENT_SOUNDS else self.step_sounds if sound in STEP_SOUNDS else self.sounds).append(heard)
        self.heard.append(heard)
        r.i64()  # seed
    elif name == "sound_entity":
        # ClientboundSoundEntityPacket: the holder, the source, the entity's id, volume, pitch, seed. The client plays nothing for
        # an entity it does not know.
        sound = _read_sound(r)
        source, entity = r.varint(), r.varint()
        assert entity == self.entity_id or entity in self.entities, f"a sound of entity {entity}, which was never shown"
        self.entity_sounds.append((sound, source, entity, r.f32(), r.f32()))
        r.i64()  # seed
        r.done()
    elif name == "commands":
        self.commands = read_once(parse_commands, r)
        return
    elif name == "stop_sound":   # ClientboundStopSoundPacket: bit 0 a source follows, bit 1 a sound
        flags = r.u8()
        source = r.varint() if flags & 1 else None
        self.stopped_sounds.append((source, r.str() if flags & 2 else None))
    r.done()


Client.apply_menu_packet = _apply_menu_packet


def custom_click(name: str, payload=None) -> bytes:
    """ServerboundCustomClickActionPacket: an identifier, and within a length a tag, or the byte of none."""
    tag = nbt(payload) if payload is not None else b"\x00"
    return mc_str(name) + varint(len(tag)) + tag


def java_round(v: float) -> int:
    """Math.round: nearest, ties towards positive infinity."""
    import math
    return math.floor(v + 0.5)


def pack_degrees(angle: float) -> int:
    """Mth.packDegrees as a signed byte. Float arithmetic, as the server must do it: what is beyond a float is infinite, what is
    beyond an int its end, and of what is no number it is nought."""
    import math

    def f32(v: float) -> float:
        try:
            return struct.unpack(">f", struct.pack(">f", v))[0]
        except OverflowError:
            return math.copysign(math.inf, v)
    turns = f32(f32(f32(angle) * 256.0) / 360.0)
    b = (0 if math.isnan(turns) else math.floor(max(-2.0 ** 31, min(turns, 2.0 ** 31 - 1)))) & 0xFF
    return b - 256 if b >= 128 else b


def direction_from_rotation(pitch: float, yaw: float) -> tuple[float, float, float]:
    """Vec3.directionFromRotation(xRot, yRot) - Entity.getForward - to the bit: in float arithmetic, off Mth's table of
    65536 sines ("(float) Math.sin(i / 10430.378350470453)", and 0, 1, 0, -1 at the quarters), the nearest one."""
    import math
    f32 = lambda v: struct.unpack(">f", struct.pack(">f", v))[0]  # noqa: E731
    steps = 10430.378350470453
    quarters = {0: 0.0, 16384: 1.0, 32768: 0.0, 49152: -1.0}
    at = lambda i: quarters.get(i & 65535, f32(math.sin((i & 65535) / steps)))  # noqa: E731
    sin = lambda v: (-1.0 if v < 0 else 1.0) * at(int(abs(v) * steps + 0.5))  # noqa: E731    (int() cuts, as (long) does)
    cos = lambda v: at(int(abs(v) * steps + 16384.0 + 0.5))  # noqa: E731
    about, up = f32(f32(-f32(yaw) * f32(0.017453292)) - f32(3.1415927)), f32(-f32(pitch) * f32(0.017453292))
    flat = -cos(up)
    return f32(sin(about) * flat), sin(up), f32(cos(about) * flat)


def read_lp_vec3(r: Reader) -> tuple[float, float, float]:
    """LpVec3.read"""
    lowest = r.u8()
    if lowest == 0:
        return (0.0, 0.0, 0.0)
    middle = r.u8()
    buffer = (r.u32() << 16) | (middle << 8) | lowest
    scale = lowest & 3
    if lowest & 4:
        scale |= r.varint() << 2
    unpack = lambda v: min(v & 32767, 32766) * 2.0 / 32766.0 - 1.0  # noqa: E731
    return (unpack(buffer >> 3) * scale, unpack(buffer >> 18) * scale, unpack(buffer >> 33) * scale)


def lp_vec3(v: tuple) -> bytes:
    """LpVec3.write: a vector by its longest side - which is told in whole numbers - and a thirty-two thousandth of it."""
    longest = max(abs(c) for c in v)
    if longest < 3.051944088384301e-5:
        return b"\x00"
    scale = math.ceil(longest)
    partial = scale & 3 != scale
    buffer = scale & 3 | (4 if partial else 0)
    for shift, c in zip((3, 18, 33), v):
        buffer |= java_round((c / scale * 0.5 + 0.5) * 32766.0) << shift
    return bytes([buffer & 0xFF, buffer >> 8 & 0xFF]) + struct.pack(">I", buffer >> 16) + (varint(scale >> 2) if partial else b"")


VARIANT_SERIALIZERS = {SERIALIZER[k] for k in ("kCowVariant", "kCowSoundVariant", "kPigVariant", "kPigSoundVariant", "kChickenVariant",
                                               "kChickenSoundVariant", "kFrogVariant", "kCatVariant", "kCatSoundVariant",
                                               "kZombieNautilusVariant", "kWolfVariant", "kWolfSoundVariant")}


def read_entity_data(r: Reader) -> dict[int, tuple]:
    """{accessor id: (serializer id, value)} up to the 0xFF end marker."""
    out = {}
    while True:
        index = r.u8()
        if index == 0xFF:
            return out
        ser = r.varint()
        if ser == SERIALIZER["kByte"]:
            value = r.u8()
        elif ser == SERIALIZER["kFloat"]:
            value = r.f32()
        elif ser == SERIALIZER["kBoolean"]:
            value = r.bool()
        elif ser == SERIALIZER["kInt"]:                 # (a VarInt of an int: a score may be less than nothing)
            value = r.svarint()
        elif ser == SERIALIZER["kLong"]:                # (EntityDataSerializers.LONG: ByteBufCodecs.VAR_LONG)
            value = r.varlong()
        elif ser in (SERIALIZER["kPose"], SERIALIZER["kHumanoidArm"], SERIALIZER["kArmadilloState"], SERIALIZER["kDirection"],
                     SERIALIZER["kSnifferState"], SERIALIZER["kDyeColor"], SERIALIZER["kCopperGolemState"],
                     SERIALIZER["kWeatheringCopperState"]):
            value = r.varint()                          # (an armadillo's state, a sniffer's, a golem's, a Direction: ByteBufCodecs.idMapper)
        elif ser in VARIANT_SERIALIZERS:                # a farm animal's variant, its sound variant, a frog's, a cat's: a registry id (holderRegistry)
            value = r.varint()
        elif ser == SERIALIZER["kPaintingVariant"]:     # PaintingVariant.STREAM_CODEC (holder): one more than a registry id, 0 for one told in full
            value = r.varint() - 1
            assert value >= 0, "a painting's variant told in full: not modelled"
        elif ser == SERIALIZER["kVillagerData"]:        # VillagerData.STREAM_CODEC: the kind and the trade, registry ids, then the level
            value = (r.varint(), r.varint(), r.varint())
        elif ser == SERIALIZER["kItemStack"]:
            value = read_item(r)
        elif ser == SERIALIZER["kString"]:              # (EntityDataSerializers.STRING: ByteBufCodecs.STRING_UTF8)
            value = r.str()
        elif ser == SERIALIZER["kComponent"]:           # a text component as a tag
            value = r.nbt()
        elif ser == SERIALIZER["kOptionalComponent"]:   # whether there is one, then the text component as a tag
            value = r.nbt() if r.bool() else None
        elif ser == SERIALIZER["kRotations"]:           # three floats: degrees about x, y, z
            value = (r.f32(), r.f32(), r.f32())
        elif ser == SERIALIZER["kBlockPos"]:
            value = unpack_block_pos(r.u64())
        elif ser == SERIALIZER["kOptionalBlockPos"]:    # whether there is one, then the position (a sleeper's bed)
            value = unpack_block_pos(r.u64()) if r.bool() else None
        elif ser == SERIALIZER["kOptionalLivingEntityReference"]:   # whether there is one, then its UUID (whose a tame animal is)
            value = r.uuid() if r.bool() else None
        elif ser == SERIALIZER["kOptionalGlobalPos"]:   # whether there is one, then the dimension's name and the position
            value = (r.str(), unpack_block_pos(r.u64())) if r.bool() else None
        elif ser == SERIALIZER["kBlockState"]:          # a block state's id
            value = r.varint()
        elif ser == SERIALIZER["kVector3"]:
            value = (r.f32(), r.f32(), r.f32())
        elif ser == SERIALIZER["kQuaternion"]:
            value = (r.f32(), r.f32(), r.f32(), r.f32())
        elif ser == SERIALIZER["kOptionalBlockState"]:  # a block state's id - nought for none (an enderman's block)
            value = r.varint() or None
        elif ser == SERIALIZER["kOptionalUnsignedInt"]:  # one more than the number - nought for none (whom a frog's tongue is out for)
            told = r.varint()
            value = told - 1 if told else None
        elif ser in (SERIALIZER["kParticle"], SERIALIZER["kParticles"]):
            # ParticleTypes.STREAM_CODEC, a list of: the type, then its options - of the types an
            # effect shows, the coloured swirl alone has any (ColorParticleOption: an int, ARGB).
            # (An area effect cloud shows one: that swirl as well, unless a tag says another - or a dragon's breath, whose option is
            # a float: PowerParticleOption. What a tag says may be any: those are read as in level_particles.)
            value = []
            for _ in range(1 if ser == SERIALIZER["kParticle"] else r.varint()):
                kind = r.varint()
                read = PARTICLE_OPTIONS.get(PARTICLE_NAMES[kind], lambda r: None)
                value.append((kind, r.u32() if kind == EFFECT["kColouredParticle"] else r.f32() if kind == PARTICLE["kDragonBreath"] else read(r)))
        else:
            raise AssertionError(f"entity data of serializer {ser} is not known to the test client")
        assert index not in out, f"entity data {index} twice in one packet"
        out[index] = (ser, value)


class Entity:
    """One entity as a client holds it."""

    def __init__(self, eid: int, uuid: str, etype: int, pos: tuple, velocity: tuple, pitch: int, yaw: int, head: int, data: int):
        self.id, self.uuid, self.type = eid, uuid, etype
        self.base = pos          # VecDeltaCodec base: what deltas are relative to
        self.pos = pos
        self.velocity = velocity
        self.spawned = (pos, velocity)   # as add_entity gave them
        self.faced = (yaw, pitch, head)  # ...and how it was turned then: the three angles, packed
        self.yaw, self.pitch = yaw * 360 / 256, pitch * 360 / 256   # degrees, as unpacked or as sent in full
        self.head = head         # packed
        self.on_ground = False
        self.object_data = data
        self.data: dict[int, tuple] = {}
        self.bundled = False     # arrived between two bundle delimiters
        self.steps: list[int] = []   # tick counts of the path steps received, in order
        self.at_once: bool | None = None        # ...and whether the last way was to be begun at once, whatever was left of the one before
        self.equipment: dict[int, tuple] = {}   # EquipmentSlot ordinal -> stack, for the slots that hold something
        self.attributes: dict[int, tuple] = {}  # attribute id -> (base, [(modifier id, amount, operation)]), as last told
        self.leash_holder = 0    # set_entity_link: the id of who holds its lead, 0 for nobody
        self.power = None        # projectile_power: what a client speeds the fireball up by, as last told
        self.passengers: list[int] = []         # set_passengers: the ids of who sits on it, the first in front, as last told

    def delta(self, xa: int, ya: int, za: int) -> None:
        """VecDeltaCodec.decode, then the result becomes the new base."""
        if xa or ya or za:
            self.base = tuple(b if d == 0 else (java_round(b * 4096.0) + d) / 4096.0 for b, d in zip(self.base, (xa, ya, za)))
        self.pos = self.base


def _apply_entity_packet(self: "Client", name: str, r: Reader) -> None:
    log = self.entity_log
    if name == "bundle_delimiter":
        r.done()
        self.in_bundle = not self.in_bundle
        log.append((name, None, self.in_bundle))
        if not self.in_bundle:
            # What came in the bundle is there together, and then a tick of the client's may pass. ItemEntity.tick begins "if
            # (getItem().isEmpty()) discard()", on this side too; and what comes for such an item later finds nobody
            # (handleSetEntityData: "if (entity != null)").
            for eid in self._bundled:
                if eid in self.entities and self.entities[eid].type == ENTITY_TYPE["kItem"] \
                        and self.entities[eid].data.get(ITEM_DATA["kItem"], (0, None))[1] is None:
                    del self.entities[eid]
                    self.vanished.add(eid)
            self._bundled.clear()
        return
    if name == "remove_entities":
        ids = [r.varint() for _ in range(r.varint())]
        r.done()
        for eid in ids:
            if eid not in self.entities and (eid in self.left_behind or eid in self.vanished):
                self.left_behind.discard(eid)   # of the level before the last `respawn`
                self.vanished.discard(eid)
                log.append((name, eid, None))
                continue
            assert eid in self.entities, f"remove_entities for {eid}, which this client was never shown"
            del self.entities[eid]
            for e in self.entities.values():     # Entity.setRemoved: it gets off, on this side too
                if eid in e.passengers:
                    e.passengers.remove(eid)
            log.append((name, eid, None))
        return
    if name == "set_passengers":   # handleSetEntityPassengersPacket: the whole list, in its order; of nobody it knows, nothing
        eid, on = r.varint(), [r.varint() for _ in range(r.varint())]
        r.done()
        if eid in self.entities:
            for e in self.entities.values():     # (who gets on here has got off whatever it sat on)
                e.passengers = [who for who in e.passengers if who not in on]
            self.entities[eid].passengers = on
        log.append((name, eid, tuple(on)))
        return
    if name == "entity_event":   # the one entity packet whose id is a plain int
        eid, event = r.i32(), r.u8()
        r.done()
        if eid in self.vanished:
            return
        assert eid == self.entity_id or eid in self.entities, f"entity_event for unknown entity {eid}"
        if 24 <= event <= 28 and eid == self.entity_id:   # LocalPlayer.handleEntityEvent: its permission level
            self.permission_level = event - 24
        if event == 55 and eid in self.entities:   # LivingEntity.handleEntityEvent: swap the hands
            eq = self.entities[eid].equipment
            main, off = eq.pop(0, None), eq.pop(1, None)
            if off is not None:
                eq[0] = off
            if main is not None:
                eq[1] = main
        log.append((name, eid, event))
        return
    if name == "set_entity_link":   # handleEntityLinkPacket: two plain ints; the holder may be nobody this client has (yet)
        eid, holder = r.i32(), r.i32()
        r.done()
        assert eid in self.entities, f"set_entity_link for unknown entity {eid}"
        self.entities[eid].leash_holder = holder
        log.append((name, eid, holder))
        return
    eid = r.varint()
    if eid in self.vanished and name != "add_entity":
        return
    if name == "set_entity_motion" and eid == self.entity_id:   # handleSetEntityMotion: the player's own, of a hit
        self.own_velocity = read_lp_vec3(r)
        r.done()
        log.append((name, eid, self.own_velocity))
        return
    if name == "add_entity_motion":  # handleAddEntityMotion: "entity.lerpMotion(entity.getDeltaMovement().add(impulse))"
        impulse = read_lp_vec3(r)
        r.done()
        assert eid == self.entity_id or eid in self.entities, f"add_entity_motion for unknown entity {eid}"
        if eid == self.entity_id:
            self._thrown = impulse
        else:
            self.entities[eid].velocity = tuple(a + b for a, b in zip(self.entities[eid].velocity, impulse))
        self.pushes.append((eid, impulse))
        log.append((name, eid, impulse))
        return
    if name == "take_item_entity":   # handleTakeItemEntity
        collector, amount = r.varint(), r.varint()
        r.done()
        assert eid in self.entities, f"take_item_entity for unknown entity {eid}"
        # (Told to whoever sees what is taken, which who takes it may be out of sight of: the client then shows nobody take it.)
        log.append((name, eid, (collector, amount)))
        return
    if name == "swing_animation":
        hand, kind, duration = r.varint(), r.varint(), r.varint()
        r.done()
        assert eid == self.entity_id or eid in self.entities, f"swing_animation for unknown entity {eid}"
        log.append((name, eid, (hand, kind, duration)))
        return
    if name == "set_equipment":      # handleSetEquipment
        assert eid in self.entities, f"set_equipment for unknown entity {eid}"
        changed = {}
        while True:
            slot = r.u8()
            assert slot & 0x7F < 8, f"equipment slot {slot & 0x7F}"
            assert slot & 0x7F not in changed, "an equipment slot twice in one packet"
            changed[slot & 0x7F] = read_item(r)
            if not slot & 0x80:
                break
        r.done()
        for slot, stack in changed.items():
            if stack is None:
                self.entities[eid].equipment.pop(slot, None)
            else:
                self.entities[eid].equipment[slot] = stack
        log.append((name, eid, changed))
        return
    if name == "update_attributes":   # handleUpdateAttributes
        # ClientboundUpdateAttributesPacket: VarInt entity; then, at most 128 times, an attribute
        # (its id in minecraft:attribute), a double base, and its modifiers - an identifier, a
        # double and the operation's id each. The client sets the base and puts these modifiers
        # in the place of all it had: one that is named twice makes it throw, and so does an
        # entity that is not alive (which it cannot tell here: the server's tests name mobs).
        count = r.varint()
        assert count <= 128, f"update_attributes names {count} attributes"
        told = {}
        for _ in range(count):
            attribute, base = r.varint(), r.f64()
            modifiers = [(r.str(), r.f64(), r.varint()) for _ in range(r.varint())]
            assert attribute < ATTRIBUTE["kCount"] and attribute not in told, f"attribute {attribute} in update_attributes"
            assert len({m[0] for m in modifiers}) == len(modifiers), f"a modifier twice in update_attributes: {modifiers}"
            assert all(m[2] < 3 for m in modifiers), modifiers
            told[attribute] = (base, modifiers)
        r.done()
        if eid == self.entity_id:
            self.own_attributes.update(told)
        else:
            assert eid in self.entities, f"update_attributes for unknown entity {eid}"
            self.entities[eid].attributes.update(told)
        self.attribute_log.append((eid, told, self.in_bundle))
        return
    if name == "add_entity":
        e = Entity(eid, r.uuid(), r.varint(), (r.f64(), r.f64(), r.f64()), read_lp_vec3(r), r.i8(), r.i8(), r.i8(), r.varint())
        r.done()
        assert eid != self.entity_id, "the player was shown itself"
        assert eid not in self.entities, f"add_entity for {eid}, which this client already has"
        e.bundled = self.in_bundle
        self.entities[eid] = e
        self.vanished.discard(eid)
        if self.in_bundle:
            self._bundled.append(eid)
        log.append((name, eid, e.pos))
        return
    if name == "set_entity_data":
        data = read_entity_data(r)
        r.done()
        if eid == self.entity_id:
            self.own_data.update(data)
        else:
            assert eid in self.entities, f"set_entity_data for unknown entity {eid}"
            self.entities[eid].data.update(data)
        log.append((name, eid, data))
        return
    assert eid in self.entities, f"{name} for unknown entity {eid}"
    e = self.entities[eid]
    if name in ("move_entity_pos", "move_entity_pos_rot"):
        props = r.varint()
        steps = props >> 1
        if steps:
            e.at_once = r.bool()    # VecDelta.Stepped.startImmediately: in front of the steps
            for _ in range(steps):
                e.steps.append(r.varint())
                e.delta(r.i16(), r.i16(), r.i16())
        else:
            e.delta(r.i16(), r.i16(), r.i16())
        if name == "move_entity_pos_rot":
            e.yaw, e.pitch = r.i8() * 360 / 256, r.i8() * 360 / 256
        e.on_ground = bool(props & 1)
        log.append((name, eid, (steps, e.pos)))
    elif name == "move_entity_rot":
        e.on_ground = r.bool()
        e.yaw, e.pitch = r.i8() * 360 / 256, r.i8() * 360 / 256
        log.append((name, eid, (e.yaw, e.pitch)))
    elif name == "entity_position_sync":
        kind = r.varint()
        assert kind in (0, 1), f"position path type {kind}"
        if kind == 0:
            pos = (r.f64(), r.f64(), r.f64())
        else:
            count = r.varint()
            assert count >= 1
            for _ in range(count):
                pos = (r.f64(), r.f64(), r.f64())
                e.steps.append(r.varint())
            e.at_once = r.bool()    # PositionPath.Stepped: behind them
        e.base = e.pos = pos
        e.yaw, e.pitch, e.head = r.f32(), r.f32(), pack_degrees(r.f32())
        e.on_ground = r.bool()
        log.append((name, eid, (kind, pos)))
    elif name == "rotate_head":
        e.head = r.i8()
        log.append((name, eid, e.head))
    elif name == "set_entity_motion":
        e.velocity = read_lp_vec3(r)
        log.append((name, eid, e.velocity))
    elif name == "projectile_power":
        # handleProjectilePowerPacket: "if (entity instanceof AbstractHurtingProjectile projectile)
        # projectile.accelerationPower = packet.getAccelerationPower()" - a double after the id.
        e.power = r.f64()
        log.append((name, eid, e.power))
    elif name == "teleport_entity":
        # ClientPacketListener.setValuesFromPositionPacket: a PositionMoveRotation (position,
        # velocity, angles) and which of its parts are offsets from what the entity has - a set
        # of Relative as an int. The base that deltas count from is not touched.
        pos, delta = (r.f64(), r.f64(), r.f64()), (r.f64(), r.f64(), r.f64())
        yaw, pitch, relative = r.f32(), r.f32(), r.i32()
        assert relative == 0, f"teleport_entity with relative parts {relative:#x}: not modelled"
        e.pos, e.velocity, e.yaw, e.pitch = pos, delta, yaw, pitch
        e.on_ground = r.bool()
        log.append((name, eid, (pos, delta)))
    r.done()


Client.apply_entity_packet = _apply_entity_packet


# ----------------------------------------------------------------------------- play-state parsers

_ARGUMENT_NAME = {v: k for k, v in ARGUMENT.items()}
_SUGGESTION_NAME = {v: k for k, v in SUGGESTION.items()}


def parse_commands(r: Reader) -> dict:
    """ClientboundCommandsPacket as a tree: {"type", "name", "executable", "restricted", "children":
    {name: node}} and, for an argument, "parser" (a key of ARGUMENT), "properties", "suggestions";
    for a node that redirects, "redirect": the name of the root's child it goes to.

    Per node: a flags byte (bits 0-1 root / literal / argument, 4 executable, 8 redirects, 16 has
    suggestions, 32 restricted), the indices of its children, the index it redirects to, then
    its name and - an argument - its parser by id with that parser's properties (26.4: SerializableArgumentTypes), and who
    completes it by the id of a command_suggestion_type: "suggestions" is ("literal", its words), or that type's name."""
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
            parser = _ARGUMENT_NAME.get(r.varint())
            assert parser is not None, "a command argument type this client cannot read"
            node["parser"] = parser
            props = {}
            if parser in ("kInteger", "kLong", "kFloat", "kDouble", "kTime"):   # MinMaxBounds.Bounds.createStreamCodec: 1 a least, 2 a most
                bounds = r.u8()
                assert bounds < 4, bounds
                read = {"kInteger": r.i32, "kLong": r.i64, "kFloat": r.f32, "kDouble": r.f64, "kTime": r.i32}[parser]
                if bounds & 1:
                    props["min"] = read()
                if bounds & 2:
                    props["max"] = read()
            elif parser == "kEntity":   # EntityArgument.STREAM_CODEC: bit 0, one at most; bit 1, players only
                mask = r.u8()
                props = {"amount": "single" if mask & 1 else "multiple", "type": "players" if mask & 2 else "entities"}
            elif parser in ("kResource", "kResourceSelector", "kResourceOrTag"):   # ResourceKey.REGISTRY_STREAM_CODEC: each names its registry
                props["registry"] = r.str()
            elif parser == "kScoreHolder":   # ScoreHolderArgument: whether it may be more than one
                props["amount"] = "multiple" if r.bool() else "single"
            elif parser in ("kVec2", "kVec3"):  # whether a whole number is the middle of its block
                props["center"] = r.bool()
            elif parser in ("kLootTable", "kLootPredicate", "kLootModifier", "kSlotSource", "kContextIntProvider", "kContextFloatProvider"):
                props["context"] = CONTEXT_KEY_SETS[r.varint()]     # ValidatableArgument.codecWithValidation: a registry id
            elif parser == "kPattern":  # PatternStringArgument: the pattern, and what is said of who does not fit it (a component, or none)
                props["pattern"] = r.str()
                props["error"] = r.nbt() if r.bool() else None
            node["properties"] = props
            if flags & 16:
                who = _SUGGESTION_NAME[r.varint()]
                node["suggestions"] = ("literal", [r.str() for _ in range(r.varint())]) if who == "kLiteral" else \
                    {"kAskServer": "minecraft:ask_server", "kAvailableSounds": "minecraft:available_sounds",
                     "kSummonableEntities": "minecraft:summonable_entities", "kPostEffects": "minecraft:post_effects"}[who]
        nodes.append(node)
    root = nodes[r.varint()]
    r.done()
    assert root["type"] == "root"
    for node in nodes:
        node["children"] = {nodes[i]["name"]: nodes[i] for i in node.pop("child_ids")}
        if "redirect_id" in node:
            node["redirect"] = nodes[node.pop("redirect_id")].get("name", "")   # "" is the root (execute run)
    return root


def parse_login(r: Reader) -> dict:
    p = {"entity_id": r.i32(), "hardcore": r.bool(), "dimensions": [r.str() for _ in range(r.varint())],
         "max_players": r.varint(), "view_distance": r.varint(), "simulation_distance": r.varint(),
         "reduced_debug": r.bool(), "respawn_screen": r.bool(), "limited_crafting": r.bool(),
         "dimension_type": r.varint(), "dimension": r.str(), "game_mode": r.varint(),
         "previous_game_mode": r.varint() - 1, "is_flat": r.bool()}
    if r.bool():
        p["death"] = (r.str(), r.i64())
    p.update(portal_cooldown=r.varint(), sea_level=r.varint(), online_mode=r.bool(), secure_chat=r.bool())
    r.done()
    return p


def _paletted(r: Reader, entries: int, direct_bits_from: int) -> dict:
    bits = r.u8()
    if bits == 0:
        return {"bits": 0, "palette": [r.varint()], "longs": []}
    palette = None
    if bits < direct_bits_from:
        palette = [r.varint() for _ in range(r.varint())]
    per_long = 64 // bits
    longs = [r.u64() for _ in range((entries + per_long - 1) // per_long)]
    return {"bits": bits, "palette": palette, "longs": longs}


def paletted_get(c: dict, index: int) -> int:
    if c["bits"] == 0:
        return c["palette"][0]
    per_long = 64 // c["bits"]
    v = (c["longs"][index // per_long] >> ((index % per_long) * c["bits"])) & ((1 << c["bits"]) - 1)
    return c["palette"][v] if c["palette"] is not None else v


def pack_block_pos(x: int, y: int, z: int) -> bytes:
    """BlockPos.asLong: x:26 | z:26 | y:12."""
    return struct.pack(">Q", ((x & 0x3FFFFFF) << 38) | ((z & 0x3FFFFFF) << 12) | (y & 0xFFF))


def unpack_block_pos(v: int) -> tuple[int, int, int]:
    def signed(n: int, bits: int) -> int:
        return n - (1 << bits) if n >> (bits - 1) else n
    return signed(v >> 38, 26), signed(v & 0xFFF, 12), signed((v >> 12) & 0x3FFFFFF, 26)


def item_stack(item: int, count: int = 1, components: dict | None = None, removed: tuple = ()) -> bytes:
    """ItemStack as the client sends it in set_creative_mode_slot (OPTIONAL_UNTRUSTED_STREAM_CODEC):
    count, item, then the component patch with every value length-prefixed. `components` maps a
    component name ("kDamage") to its already encoded value; `removed` names components taken away."""
    if count <= 0:
        return varint(0)
    components = components or {}
    out = varint(count) + varint(item) + varint(len(components)) + varint(len(removed))
    for name, value in components.items():
        out += varint(COMPONENT[name]) + varint(len(value)) + value
    for name in removed:
        out += varint(COMPONENT[name])
    return out


# ---- HashOps (net.minecraft.util.HashOps over Guava's Hashing.crc32c()): what a client makes of a component
# to say which value it holds without sending it. A Codec encodes the value into it, and every create* hashes a
# tag byte and the value - numbers little-endian, a string as its UTF-16 units, a hash inside another as its four
# bytes, lowest first. The value is spelled here as the Codec encodes it, with the classes a tag is spelled
# with (nbt(), above) - but a bool is a boolean here and no byte: Codec.BOOL is not Codec.BYTE to HashOps. A
# list is hashed element by element, whatever they are; a dict in the order of its entries' hashes.


def _crc32c_table() -> list[int]:
    table = []
    for n in range(256):
        for _ in range(8):
            n = n >> 1 ^ 0x82F63B78 if n & 1 else n >> 1
        table.append(n)
    return table


_CRC32C = _crc32c_table()


def crc32c(data: bytes) -> int:
    crc = 0xFFFFFFFF
    for b in data:
        crc = crc >> 8 ^ _CRC32C[(crc ^ b) & 0xFF]
    return crc ^ 0xFFFFFFFF


def hash_ops(v) -> int:
    """The hash HashOps.CRC32C_INSTANCE makes of a value (above)."""
    le = lambda h: struct.pack("<I", h)   # noqa: E731
    if isinstance(v, bool):
        return crc32c(bytes((13, v)))
    if isinstance(v, Byte):
        return crc32c(struct.pack("<Bb", 6, v))
    if isinstance(v, Short):
        return crc32c(struct.pack("<Bh", 7, v))
    if isinstance(v, Long):
        return crc32c(struct.pack("<Bq", 9, v))
    if isinstance(v, int):
        return crc32c(struct.pack("<Bi", 8, v))
    if isinstance(v, Float):
        return crc32c(struct.pack("<Bf", 10, v))
    if isinstance(v, float):
        return crc32c(struct.pack("<Bd", 11, v))
    if isinstance(v, str):
        units = v.encode("utf-16-le", "surrogatepass")
        return crc32c(struct.pack("<Bi", 12, len(units) // 2) + units)
    if isinstance(v, ByteArray):
        return crc32c(b"\x0e" + bytes(b & 0xFF for b in v) + b"\x0f")
    if isinstance(v, IntArray):
        return crc32c(b"\x10" + b"".join(struct.pack("<i", i) for i in v) + b"\x11")
    if isinstance(v, LongArray):
        return crc32c(b"\x12" + b"".join(struct.pack("<q", i) for i in v) + b"\x13")
    if isinstance(v, (list, tuple)):
        return crc32c(b"\x04" + b"".join(le(hash_ops(e)) for e in v) + b"\x05")
    if isinstance(v, dict):
        entries = sorted((hash_ops(k), hash_ops(e)) for k, e in v.items())
        return crc32c(b"\x02" + b"".join(le(k) + le(e) for k, e in entries) + b"\x03")
    raise TypeError(f"no HashOps value: {v!r}")


def hashed_stack(stack) -> bytes:
    """HashedStack as container_click carries it: None, (item, count), or (item, count, components, removed) -
    `components` maps a component's name ("kDamage") to its value as its Codec encodes it (hash_ops: the client
    sends the hash) or to the hash itself as bytes; `removed` names the components taken away."""
    if stack is None:
        return b"\x00"
    item, count, components, removed = (*stack, {}, ())[:4]
    out = b"\x01" + varint(item) + varint(count) + varint(len(components))
    for name, value in components.items():
        out += varint(COMPONENT[name]) + (value if isinstance(value, bytes) else struct.pack(">I", hash_ops(value)))
    return out + varint(len(removed)) + b"".join(varint(COMPONENT[name]) for name in removed)


def interact(entity_id: int, hand: int = 0, secondary: bool = False, at: tuple = (0.0, 0.0, 0.0)) -> bytes:
    """ServerboundInteractPacket: the right button on an entity - its id, the hand (InteractionHand), where on the
    entity (Vec3.LP_STREAM_CODEC: as an offset from it), and whether the player crouches."""
    return varint(entity_id) + varint(hand) + lp_vec3(at) + (b"\x01" if secondary else b"\x00")


def move_vehicle(x: float, y: float, z: float, yaw: float = 0.0, pitch: float = 0.0, on_ground: bool = True) -> bytes:
    """ServerboundMoveVehiclePacket: where the client has taken what it steers - the place, its two angles, and whether it
    stands there. (The other way, ClientboundMoveVehiclePacket, is the same without the last: Client.vehicle_moves.)"""
    return struct.pack(">dddff?", x, y, z, yaw, pitch, on_ground)


def paddle_boat(left: bool, right: bool) -> bytes:
    """ServerboundPaddleBoatPacket: which of the two paddles of the boat it steers are moving."""
    return struct.pack(">??", left, right)


def debug_subscription_request(*names: str) -> bytes:
    """ServerboundDebugSubscriptionRequestPacket: the set of minecraft:debug_subscription values the client wants
    from now on - a count (at most 32) and their registry ids. A server tells them to an operator only
    (ServerDebugSubscribers.hasRequiredPermissions), asked again with every use."""
    return varint(len(names)) + b"".join(varint(DEBUG_SUBSCRIPTION[n]) for n in names)


def read_debug_event(r: Reader) -> tuple:
    """ClientboundDebugEventPacket: a DebugSubscription.Event - the subscription's id, then its value; of `game_events` alone
    here, a DebugGameEventInfo: the event's id in minecraft:game_event, and where it was as three doubles."""
    assert r.varint() == DEBUG_SUBSCRIPTION["kGameEvents"], "a debug event of another subscription"
    said = (r.varint(), (r.f64(), r.f64(), r.f64()))
    r.done()
    return said


def read_vibration(r: Reader) -> tuple:
    """VibrationParticleOption.STREAM_CODEC, behind a particle's id: a PositionSource - its type in
    minecraft:position_source_type, 0 for `block`, and that block, or 1 for `entity`: ("entity", its id, how far over its feet) -
    and in how many ticks it is there."""
    kind = r.varint()
    assert kind in (0, 1), "a vibration on its way to neither a block nor an entity"
    return unpack_block_pos(r.u64()) if kind == 0 else ("entity", r.varint(), r.f32()), r.varint()


# The game rules by their numbers in the registry `game_rule`, by which set_game_rule names them: GAME_RULE["pvp"].
GAME_RULE = {name.removeprefix("minecraft:"): i for i, name in enumerate(load_names("items.hpp", "kGameRuleNames"))}


def set_game_rule(*rules: tuple) -> bytes:
    """ServerboundSetGameRulePacket: a list of a rule's number and what it is to be, as a text."""
    return varint(len(rules)) + b"".join(varint(number) + mc_str(value) for number, value in rules)


# ParticleTypes.STREAM_CODEC, behind the type: what each type that has options writes of them (BlockParticleOption.streamCodec ...) - a
# colour is an int, as is how much water a geyser has.
PARTICLE_NAMES = load_names("items.hpp", "kParticleTypeNames")
_colour = lambda r: (r.i32(),)                      # noqa: E731
_spell = lambda r: (r.i32(), r.f32())               # noqa: E731
PARTICLE_OPTIONS = {
    **{f"minecraft:{name}": lambda r: r.varint() for name in ("block", "block_marker", "falling_dust", "dust_pillar", "block_crumble")},
    **{f"minecraft:{name}": _colour for name in ("entity_effect", "tinted_leaves", "flash", "geyser", "geyser_plume")},
    **{f"minecraft:{name}": _spell for name in ("dust", "effect", "instant_effect", "geyser_base", "geyser_poof")},
    "minecraft:dust_color_transition": lambda r: (r.i32(), r.i32(), r.f32()),
    "minecraft:dragon_breath": lambda r: (r.f32(),),
    "minecraft:current_down": lambda r: (r.f32(),),             # 26.4 (WaterCurrentDownParticleOptions: a radius)
    "minecraft:bubble_column_up": lambda r: (r.f32(),),         # 26.4 (BubbleColumnUpParticleOptions: how likely it bursts)
    "minecraft:sculk_charge": lambda r: (r.f32(),),
    "minecraft:shriek": lambda r: (r.varint(),),
    "minecraft:item": lambda r: _template(r),
    "minecraft:vibration": read_vibration,
    "minecraft:trail": lambda r: ((r.f64(), r.f64(), r.f64()), r.i32(), r.varint()),
}


def _debug_node(r: Reader) -> dict:
    """Node.DEBUG_STREAM_CODEC (a Target's is the same): x, y, z as ints, walkedDistance, costMalus, closed,
    the PathType's id, f."""
    return {"pos": (r.i32(), r.i32(), r.i32()), "walked": r.f32(), "malus": r.f32(), "closed": r.bool(), "type": r.varint(), "f": r.f32()}


def read_debug_entity_value(r: Reader) -> tuple:
    """ClientboundDebugEntityValuePacket: (entity id, subscription id, value) - the entity, then a
    DebugSubscription.Update: the subscription's registry id, whether there is a value (Optional) and the value
    by the subscription's own codec. None: the entity has none any more. Read here:
      entity_paths    DebugPathInfo: the Path (Path.DEBUG_STREAM_CODEC: reached, nextNodeIndex as an int, the
                      target as a block position, the nodes, then Path.DebugData - the open set as the heap held
                      it, the closed set, the targets), then maxNodeDistance and (26.4) stuckCountdown
      goal_selectors  DebugGoalInfo: a list of (priority, running, the goal class's simple name)
      brains          DebugBrainDump: name, profession, xp (an int), health and maxHealth (floats), inventory,
                      wantsGolem, angerLevel (an int), then four lists of strings - activities, behaviors,
                      memories, gossips - and two sets of block positions (pois, potentialPois)
      breezes         DebugBreezeInfo: attackTarget (an optional VarInt: its entity id) and jumpTarget (an optional block position)
    Of any other subscription the value is what is left of the packet, as bytes."""
    eid, sub = r.varint(), r.varint()
    if not r.bool():
        return eid, sub, None
    if sub == DEBUG_SUBSCRIPTION["kEntityPaths"]:
        value = {"reached": r.bool(), "next": r.i32(), "target": unpack_block_pos(r.u64())}
        for part in ("nodes", "open", "closed", "targets"):
            value[part] = [_debug_node(r) for _ in range(r.varint())]
        value["max_node_distance"], value["stuck_countdown"] = r.f32(), r.varint()
        return eid, sub, value
    if sub == DEBUG_SUBSCRIPTION["kGoalSelectors"]:
        return eid, sub, [(r.varint(), r.bool(), r.str()) for _ in range(r.varint())]
    if sub == DEBUG_SUBSCRIPTION["kBrains"]:
        value = {"name": r.str(), "profession": r.str(), "xp": r.i32(), "health": r.f32(), "max_health": r.f32(),
                 "inventory": r.str(), "wants_golem": r.bool(), "anger": r.i32()}
        for part in ("activities", "behaviors", "memories", "gossips"):
            value[part] = [r.str() for _ in range(r.varint())]
        for part in ("pois", "potential_pois"):
            value[part] = [unpack_block_pos(r.u64()) for _ in range(r.varint())]
        return eid, sub, value
    if sub == DEBUG_SUBSCRIPTION["kBreezes"]:
        return eid, sub, {"target": r.varint() if r.bool() else None, "jump": unpack_block_pos(r.u64()) if r.bool() else None}
    return eid, sub, r.take(r.remaining())


def parse_block_update(r: Reader) -> tuple[tuple[int, int, int], int]:
    pos = unpack_block_pos(r.u64())
    state = r.varint()
    r.done()
    return pos, state


def parse_section_blocks_update(r: Reader) -> dict[tuple[int, int, int], int]:
    """{(x, y, z): state} in world coordinates."""
    packed = r.u64()

    def signed(n: int, bits: int) -> int:
        return n - (1 << bits) if n >> (bits - 1) else n
    sx, sy, sz = signed(packed >> 42, 22), signed(packed & 0xFFFFF, 20), signed((packed >> 20) & 0x3FFFFF, 22)
    out = {}
    for _ in range(r.varint()):
        v = 0
        for shift in range(0, 70, 7):  # VarLong
            b = r.u8()
            v |= (b & 0x7F) << shift
            if not b & 0x80:
                break
        local = v & 0xFFF
        out[(sx * 16 + (local >> 8), sy * 16 + (local & 15), sz * 16 + ((local >> 4) & 15))] = v >> 12
    r.done()
    return out


def _light_data(r: Reader) -> dict:
    # ByteBufCodecs.BIT_SET: BitSet.toByteArray() as a byte array (little-endian, no trailing zero byte).
    masks = [r.byte_array() for _ in range(4)]
    for m in masks:
        assert not m or m[-1] != 0, f"bit set with a trailing zero byte: {m.hex()}"
    sky_mask, block_mask, empty_sky, empty_block = [int.from_bytes(m, "little") for m in masks]
    sky = [r.byte_array() for _ in range(r.varint())]
    block = [r.byte_array() for _ in range(r.varint())]
    assert all(len(a) == 2048 for a in sky + block)
    assert len(sky) == bin(sky_mask).count("1") and len(block) == bin(block_mask).count("1")

    def by_section(mask: int, arrays: list) -> dict:
        it = iter(arrays)
        return {i: next(it) for i in range(mask.bit_length()) if mask >> i & 1}
    return {"sky_mask": sky_mask, "block_mask": block_mask, "empty_sky": empty_sky, "empty_block": empty_block,
            "sky": by_section(sky_mask, sky), "block": by_section(block_mask, block)}


def light_get(array: bytes, x: int, y: int, z: int) -> int:
    """One nibble of a 2048-byte light array; x, y, z are section-local."""
    i = (y << 8) | (z << 4) | x
    return (array[i >> 1] >> ((i & 1) * 4)) & 15


def parse_light_update(r: Reader) -> dict:
    out = {"x": struct.unpack(">i", struct.pack(">I", r.varint()))[0], "z": struct.unpack(">i", struct.pack(">I", r.varint()))[0]}
    out.update(_light_data(r))
    r.done()
    return out


def parse_chunk(r: Reader, sections: int = 24) -> dict:
    c = {"x": r.i32(), "z": r.i32(), "heightmaps": {}}
    for _ in range(r.varint()):
        kind = r.varint()
        c["heightmaps"][kind] = r.long_array()
    data = Reader(r.byte_array())
    c["sections"] = []
    for _ in range(sections):
        c["sections"].append({"non_air": data.i16(), "fluids": data.i16(),
                              "blocks": _paletted(data, 4096, 9), "biomes": _paletted(data, 4096, 9)})
    data.done()
    # BlockEntityInfo: packed x << 4 | z, y, type, and the update tag (TAG_End for none).
    c["block_entities"] = []
    for _ in range(r.varint()):
        xz, y, kind = r.u8(), r.i16(), r.varint()
        tag = None
        if r.d[r.i] == 0:
            r.take(1)
        else:
            tag = r.nbt()
        c["block_entities"].append(((xz >> 4, y, xz & 15), kind, tag))
    c["light"] = _light_data(r)
    r.done()
    return c


def chunk_block(c: dict, x: int, y: int, z: int, min_y: int = -64) -> int:
    """Block state at chunk-local x, z and world y of a parsed chunk."""
    s = c["sections"][(y - min_y) >> 4]
    return paletted_get(s["blocks"], (((y - min_y) & 15) << 8) | (z << 4) | x)


def heightmap_get(longs: list[int], index: int, bits: int = 9) -> int:
    per_long = 64 // bits
    return (longs[index // per_long] >> ((index % per_long) * bits)) & ((1 << bits) - 1)
