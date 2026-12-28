# SPDX-License-Identifier: GPL-3.0-or-later
"""block_sounds.hpp: what a block sounds like (BlockSoundSet): `minecraft:block_sound_set`, data/minecraft/block_sound_set/*.json, and which of
them each block names (BlockBehaviour.Properties.sound). Any of its five sounds may be none. A data pack may change what is in a set and add to them
(server/packs/read/block_sounds.cpp); which one a block names no pack changes. Asked by world::sounds_of (world/block_sounds.hpp)."""
from __future__ import annotations

import json

import gen_game
from mcgen import die

NO_SOUND = 0xFFFF
FIELDS = ("break_sound", "step_sound", "place_sound", "hit_sound", "fall_sound")
MOST_STEPS = 1.0   # a step is not louder than it is here: Game::play_step takes who is near by that


def emit(hdr: str, data, game: dict, static_regs: dict, sets: list[str], block_ids: dict[str, int], cfloat) -> str:
    """`sets`: the entries of minecraft:block_sound_set in the order of their numbers."""
    sounds = {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    number = {n: i for i, n in enumerate(sets)}
    def heard(its, path: str) -> str:
        """SoundEvent.CODEC: a name - or one written out, which of the jar's (fire's, as it breaks) is another entry's all the same."""
        if isinstance(its, dict):
            if set(its) != {"sound_id"} or its["sound_id"] not in sounds:
                die(f"{path}: a sound of its own, {its}")
            its = its["sound_id"]
        return str(sounds[its])

    rows = []
    for name in sets:
        path = f"data/minecraft/block_sound_set/{name.split(':', 1)[1]}.json"
        its = json.loads(data.zip.read(path))
        if set(its) - {"volume", "pitch", *FIELDS}:
            die(f"{path}: a set of block sounds with {sorted(its)}")
        if its.get("volume", 1.0) > MOST_STEPS:
            die(f"{path}: louder than one - read gen_sounds.MOST_STEPS")
        rows.append("    {" + ", ".join(heard(its[f], path) if f in its else "kNoSound" for f in FIELDS) +
                    f", {cfloat(its.get('volume', 1.0))}, {cfloat(its.get('pitch', 1.0))}}},  // {name.split(':', 1)[1]}\n")
    of = []
    for name in sorted(block_ids, key=block_ids.get):
        its, hooks = game["blocks"][name]["sound"], game["blocks"][name]["hooks"]
        if hooks.get("getSounds", "BlockBehaviour") not in {"BlockBehaviour"} | gen_game.SOUND_BY_STATE:
            die(f"{name}: {hooks['getSounds']}.getSounds says which set by more than the block (world::sounds_of)")
        of.append(number[its["set"]] if its.get("set") else None)
    if [n for n in block_ids if game["blocks"][n]["hooks"].get("getSounds") in gen_game.SOUND_BY_STATE] != ["minecraft:decorated_pot"]:
        die("gen_sounds: other blocks than the decorated pot say which set they have by their state")
    return "".join([hdr, """
namespace proto::gen::block_sound {

inline constexpr unsigned short kNoSound = """, str(NO_SOUND), """;
// BlockSoundSet: sound events, kNoSound for one there is not.
struct Set {
    unsigned short broken, step, place, hit, fall;
    float volume, pitch;
};
// By minecraft:block_sound_set.
inline constexpr Set kSets[""", str(len(rows)), "] = {\n", *rows, """};
// ...and which of them a block has, by its number; kNone: none (Properties.noSound).
inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned short kOf[""", str(len(of)), "] = {\n    ", ", ".join("kNone" if v is None else str(v) for v in of), """};
// DecoratedPotBlock.getSounds: one that is cracked has this.
inline constexpr unsigned short kPotCracked = """, str(number["minecraft:decorated_pot_cracked"]), """;

}  // namespace proto::gen::block_sound
"""])
