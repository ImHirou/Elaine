# SPDX-License-Identifier: GPL-3.0-or-later
# What a data pack brings that a client is told of as it is configured (docs/conventions/data-packs.md, "What a client is told"): what animals
# are and sound like, what a block makes of a sulfur cube, what is played, worn, said. What a vanilla server makes of the same is compared by
# tools/vanilla/record_steps/login.py.

LOGIN_COW = {"asset_id": "x:cow", "baby_asset_id": "x:cow_baby"}
LOGIN_VOICE = {"ambient_sound": {"sound_id": "x:ambient"}, "hurt_sound": {"sound_id": "x:hurt", "range": 40.0}, "death_sound": {"sound_id": "x:death"},
               "step_sound": "minecraft:entity.cow.step"}
LOGIN_CUBE = {"items": ["minecraft:stone", "minecraft:stick"], "attribute_modifiers": [{"attribute": "scale", "id": "x:larger", "amount": 1, "operation": "add_value"}],
              "buoyant": True, "contact_damage": {"damage_type": "cactus", "attribute_to_source": False, "amount": 3},
              "knockback_modifiers": {"horizontal_power": 1, "vertical_power": 1},
              "sound_settings": {"hit_sound": {"sound_id": "x:thud"}, "push_sound": "block.anvil.use", "push_sound_impulse_threshold": 1, "push_sound_cooldown": 1}}
LOGIN_ONE_OF_EACH = {
    "x/cow_variant/mine.json": {**LOGIN_COW, "model": "cold", "spawn_conditions": [{"priority": 9}]},
    "x/pig_variant/never.json": {**LOGIN_COW, "spawn_conditions": [{"priority": 9, "condition": {"type": "biome", "biomes": "desert"}}]},
    "x/chicken_variant/night.json": {**LOGIN_COW, "spawn_conditions": [{"priority": 9, "condition": {"type": "moon_brightness", "range": {"max": 0}}}]},
    "x/frog_variant/mine.json": {"asset_id": "x:frog", "spawn_conditions": [{"priority": 9, "condition": {"type": "biome", "biomes": ["desert", "plains"]}}]},
    "x/cat_variant/mine.json": {**LOGIN_COW, "spawn_conditions": [{"priority": 9}]},
    "x/zombie_nautilus_variant/mine.json": {"asset_id": "x:nautilus", "spawn_conditions": [{"priority": 9}]},
    "x/cow_sound_variant/mine.json": LOGIN_VOICE,
    "x/pig_sound_variant/mine.json": {age: {**LOGIN_VOICE, "eat_sound": "entity.cow.step"} for age in ("adult_sounds", "baby_sounds")},
    "x/chicken_sound_variant/mine.json": {age: LOGIN_VOICE for age in ("adult_sounds", "baby_sounds")},
    "x/wolf_sound_variant/mine.json": {age: {**LOGIN_VOICE, **{k + "_sound": {"sound_id": "x:" + k} for k in ("growl", "pant", "whine")}} for age in ("adult_sounds", "baby_sounds")},
    "x/cat_sound_variant/mine.json": {age: {k + "_sound": {"sound_id": "x:" + k} for k in ("ambient", "stray_ambient", "hiss", "hurt", "death", "eat", "beg_for_food", "purr", "purreow")}
                                      for age in ("adult_sounds", "baby_sounds")},
    "x/sulfur_cube_archetype/mine.json": LOGIN_CUBE,
    "x/jukebox_song/mine.json": {"sound_event": {"sound_id": "x:song"}, "description": "Mine", "length_in_seconds": 1.51, "comparator_output": 6},
    "x/instrument/mine.json": {"sound_event": {"sound_id": "x:horn"}, "use_duration": 1.25, "range": 80, "durability_damage": 2, "description": "Mine"},
    "x/trim_pattern/mine.json": {"asset_id": "x:dots", "description": "Dots", "decal": True},
    "x/trim_material/mine.json": {"palette_id": "x:glass", "description": {"text": "Glass", "color": "aqua"}},
    "x/banner_pattern/mine.json": {"asset_id": "x:moon", "translation_key": "x.moon"},
    "x/decorated_pot_pattern/mine.json": {"asset_id": "x:moon"},
    "x/chat_type/mine.json": {"chat": {"translation_key": "x", "parameters": ["content"]}, "narration": {"translation_key": "x", "parameters": []}},
    "x/dialog/mine.json": {"type": "notice", "title": "Mine"},
}


def _login_kinds() -> list:
    """The registries of these files, and the name of what each brings."""
    return [(path.split("/")[1], f"x:{path.split('/')[2].removesuffix('.json')}") for path in LOGIN_ONE_OF_EACH]


def _login_in(w: _PacksWorld, name: str = "Alice") -> tuple:
    """A server on the world, somebody on it who is an operator, and what their client was told."""
    c = w.start().client()
    config = join(c, name)["config"]
    c.send("player_loaded")
    settle(c)
    make_op(w.srv, c, name)
    return c, config


def _login_variant(c: Client, e, accessors: dict, what: str = "kVariant") -> str | None:
    """What a client was shown an animal to be, by the name it was told of; nothing: that it was not told."""
    registry = {"kCow": "cow", "kPig": "pig", "kChicken": "chicken", "kFrog": "frog", "kCat": "cat", "kZombieNautilus": "zombie_nautilus"}
    kind = next(of for name, of in registry.items() if e.type == mc.ENTITY_TYPE[name])
    shown = e.data.get(accessors[what])
    return shown and c.registries[f"minecraft:{kind}_{'variant' if what == 'kVariant' else 'sound_variant'}"][shown[1]]


@test()
def login_a_client_is_told_of_one_of_each():
    """A pack has an entry of every kind that a client is told of and whose files are read: whoever joins is told what each is, behind the jar's,
    but when an animal comes, which is the server's own. All of them are there by their names: in a dialog, on what is worn, hung and laid."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", LOGIN_ONE_OF_EACH)
        a, config = _login_in(w)
        for kind, name in _login_kinds():
            names, values = config["registries"]["minecraft:" + kind], config["values"]["minecraft:" + kind]
            assert names == [*mc.load_registry(kind), name] and list(values) == [name], (kind, names[-3:], list(values))
            assert "spawn_conditions" not in values[name], (kind, values[name])
        values = config["values"]
        assert values["minecraft:cow_sound_variant"]["x:mine"]["ambient_sound"] == {"sound_id": "x:ambient"}
        assert values["minecraft:dialog"]["x:mine"] == {"type": "minecraft:notice", "title": "Mine"}, values["minecraft:dialog"]
        assert "does not read yet" not in w.srv.read_log(), [line for line in w.srv.read_log().splitlines() if "not read" in line]

        run_command(a, "dialog show @s x:mine")
        assert a.dialog_log == ["x:mine"], a.dialog_log
        said = run_command(a, "dialog show @s x:none")["said"]
        assert "argument.resource_or_id.no_such_element" in json.dumps(said) and a.dialog_log == ["x:mine"], said
        for stack, path, kept in (('iron_chestplate[trim={pattern:"x:mine",material:"x:mine"}]', '"minecraft:trim"', '{material: "x:mine", pattern: "x:mine"}'),
                                  ('white_banner[banner_patterns=[{pattern:"x:mine",color:"red"}]]', '"minecraft:banner_patterns"', '[{color: "red", pattern: "x:mine"}]'),
                                  ('brick[provides_pottery_pattern="x:mine"]', '"minecraft:provides_pottery_pattern"', '"x:mine"')):
            run_command(a, "clear @s")
            run_command(a, "give @s " + stack)
            assert _entity_tag(a, "Alice", f"Inventory[0].components.{path}") == kept, stack
        w.stop()


@test()
def login_an_animal_comes_as_its_conditions_say():
    """Where an animal comes as which of its kind is what all the files say, the jar's and the pack's: the highest of those that hold where it
    stands. A cow is the pack's everywhere; a pig is what it was, for this is no desert; a chicken is the pack's by a new moon alone; a frog
    is one of a list of biomes that this is of. What nothing was said of - a tag names it - is not drawn. All are kept by their names."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", LOGIN_ONE_OF_EACH)
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)
        chicken = mc._constants("entities.hpp", "chicken")
        for time_, moon in ((1000, "full"), (4 * 24000 + 1000, "new")):
            run_command(a, f"time set {time_}")
            for kind, data, comes in (("cow", mc.COW_DATA, "x:mine"), ("pig", mc.PIG_DATA, None), ("chicken", chicken, "x:night" if moon == "new" else None),
                                      ("frog", mc.FROG_DATA, "x:mine"), ("cat", mc.CAT_DATA, "x:mine"), ("zombie_nautilus", mc.ZOMBIE_NAUTILUS_DATA, "x:mine")):
                e = _mob(a, "k" + "".join(p.capitalize() for p in kind.split("_")), f"summon {kind} {x + 2} {y} {z + 2}")
                assert _login_variant(a, e, data) == comes, (kind, moon, e.data)
                assert _entity_tag(a, f"@e[type={kind},limit=1]", "variant") == f'"{comes or "minecraft:temperate"}"', (kind, moon)
                run_command(a, "kill @e[type=!player]")
        e = _mob(a, "kCow", f'summon cow {x + 2} {y} {z + 2} {{variant:"minecraft:warm",sound_variant:"x:mine",NoAI:1b}}')
        assert (_login_variant(a, e, mc.COW_DATA), _login_variant(a, e, mc.COW_DATA, "kSoundVariant")) == ("minecraft:warm", "x:mine"), e.data
        w.stop()


@test(heavy=True)
def login_a_condition_asks_where_a_structure_stands():
    """A pack's cow comes in one structure alone, a buried treasure: in the block that its chest lies in, where the chunk found a place for it - not
    a block over that, and not at the height it was planned at. (This seed's nearest: a_structure_is_in_the_world digs it up. Its chunk is
    read from the disk the second time, and knows it still.)"""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"x/cow_variant/deep.json": {**LOGIN_COW, "spawn_conditions": [
            {"priority": 9, "condition": {"type": "structure", "structures": ["buried_treasure"]}}]}})
        x, z = -295, 57
        for run in ("made", "read again"):
            a = w.start(level_type="minecraft:normal", level_seed=20261123, start_timeout=60).client()
            join(a, "Alice", view=3)
            a.send("player_loaded")
            make_op(w.srv, a, "Alice")
            if run == "made":      # (she is one still when she comes back)
                collect(a)
                change_mode(a, "gamemode spectator")
            taken_to(w.srv, a, "Alice", x, 120, z, 3)
            chests = [at for at in blocks_in(a.chunks, mc.BLOCK["kChest"] - 1, 24) if (at[0], at[2]) == (x, z)]
            assert len(chests) == 1, (run, chests)
            y = chests[0][1]
            run_command(a, "tick freeze")
            for up, comes in ((0, '"x:deep"'), (1, None), (90 - y, None)):
                run_command(a, f"summon cow {x + 0.5} {y + up} {z + 0.5}")
                kept = _entity_tag(a, "@e[type=cow,limit=1]", "variant")
                assert (kept == '"x:deep"') == (comes is not None), (run, up, kept)
                run_command(a, "kill @e[type=cow]")
            w.stop()


@test()
def login_what_a_filter_leaves_of_a_kind_is_what_there_is():
    """A pack takes the jar's own temperate cow and its classic voice away: one that nothing says anything of is the first that is left, and a
    client, which has the jar's all the same, is shown that. With all of them gone and none in their place no server starts."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {}, ["^cow_variant/temperate", "^cow_sound_variant/classic"])
        a, config = _login_in(w)
        assert config["registries"]["minecraft:cow_variant"] == mc.load_registry("cow_variant")
        x, y, z = (int(v) for v in SPAWN)
        for tag in ("", " {NoAI:1b}"):
            e = _mob(a, "kCow", f"summon cow {x + 2} {y} {z + 2}{tag}")
            assert (_login_variant(a, e, mc.COW_DATA), _login_variant(a, e, mc.COW_DATA, "kSoundVariant")) == ("minecraft:cold", "minecraft:moody"), (tag, e.data)
            assert _entity_tag(a, "@e[type=cow,limit=1]", "variant") == '"minecraft:cold"', tag
            run_command(a, "kill @e[type=!player]")
        w.stop()
        _ground_pack(w.path, "p", {}, ["^cow_variant/"])
        try:
            Server(EXE, world=w.path).stop()
        except RuntimeError as e:
            assert "must be non-empty: minecraft:cow_variant" in str(e), str(e)[-2000:]
        else:
            raise AssertionError("it was opened")


@test()
def login_an_animal_sounds_as_its_file_says():
    """A voice of a pack has sounds of its own, by names that a client's resource pack knows: a cow that is hurt is heard by them, as far as they
    say, and one that dies; a young pig as its own set says."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", LOGIN_ONE_OF_EACH)
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)
        for kind, far, age in (("cow", 2, 0), ("cow", 30, 0), ("pig", 2, -24000), ("chicken", 2, 0), ("wolf", 2, 0), ("cat", 2, 0)):
            _mob(a, "k" + kind.capitalize(), f'summon {kind} {x + far} {y} {z} {{sound_variant:"x:mine",NoAI:1b,Age:{age},Tags:[one]}}')
            for line, sound in (("damage @e[tag=one,limit=1] 1 generic", "x:hurt" if kind == "cat" else ("x:hurt", 40.0)), ("kill @e[tag=one]", "x:death")):
                mark = len(a.heard)
                run_command(a, line)
                # (What it says by itself comes when it comes.)
                got = [s[0] for s in a.heard[mark:] if not isinstance(s[0], int) and s[0] not in ("x:ambient", "x:stray_ambient", "x:purr", "x:purreow", "x:pant")]
                # (Thirty blocks off: what says how far it is heard is, and what does not is not.)
                assert got == ([sound] if far < 16 or isinstance(sound, tuple) else []), (kind, far, line, got)
                settle(a, ticks=12)      # (within ten ticks of a hit the next one makes no sound, be it the last)
            run_command(a, "kill @e[type=!player]", 25)
        w.stop()


@test()
def login_a_cube_is_what_the_packs_say_of_its_block():
    """An archetype of a pack's says of which items it is: stone, which is of one of the jar's as well, makes of a cube what both say - it bounces
    as the jar's says, is as large and as sharp as the pack's -; a stick, which no cube swallows and somebody has put into it, what the pack's
    says; and dirt what it always did."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", LOGIN_ONE_OF_EACH)
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)

        def value(what: str) -> float:
            return said_one(a, f"attribute @e[tag=ball,limit=1] minecraft:{what} get")["with"][2]
        for block, scale, bounces, burns in (("stone", 2.0, 0.6, True), ("stick", 2.0, 0.0, True), ("dirt", 1.0, 0.5, False)):
            _mob(a, "kSulfurCube", f'summon sulfur_cube {x + 5} {y} {z} {{Size:1,Tags:[ball],equipment:{{body:{{id:"minecraft:{block}"}}}}}}')
            settle(a, ticks=5)
            assert float(value("scale")) == scale and abs(float(value("bounciness")) - bounces) < 1e-6, (block, value("scale"), value("bounciness"))
            mark = len(a.damage_events)      # (it is touched in the tick it comes in)
            cow = _mob(a, "kCow", f"summon cow {x + 5.6} {y} {z} {{{NO_SPEED},Tags:[by]}}")
            settle(a, ticks=5)
            hits = {hit[1] for hit in a.damage_events[mark:] if hit[0] == cow.id}
            assert hits == ({mc.DAMAGE_TYPE["minecraft:cactus"]} if burns else set()), (block, hits)
            mark = len(a.heard)
            run_command(a, "damage @e[tag=ball,limit=1] 1 player_attack by @s")
            # (Of several the last says how it sounds, and they go by their paths: `slow_bouncy` is behind `mine`. Vanilla's: the probe, login_cube.)
            assert ("x:thud" in [s[0] for s in a.heard[mark:]]) == (block == "stick"), (block, a.heard[mark:])
            for _ in range(2):      # (what it leaves behind has its tag)
                run_command(a, "kill @e[type=!player]")
                settle(a, ticks=25)
        w.stop()


@test()
def login_a_cube_takes_what_no_file_of_the_jars_says():
    """Three archetypes of a pack's: one that goes off with more power than there is and after longer than anybody waits, one that throws it as far as
    a number goes, and one that gives and hurts beside another's. A cube whose block of the last two is changed for one of the first has nothing
    left of what they gave it; one that is thrown is somewhere; one that is lit counts from as far as an int goes."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {
            "x/sulfur_cube_archetype/a.json": {**LOGIN_CUBE, "items": ["stone"]},
            "x/sulfur_cube_archetype/b.json": {**LOGIN_CUBE, "items": ["stone"], "attribute_modifiers": [
                {"attribute": "bounciness", "id": "x:b", "amount": 0.125, "operation": "add_value"}], "knockback_modifiers": {"horizontal_power": 3e38, "vertical_power": -3e38}},
            "x/sulfur_cube_archetype/c.json": {**LOGIN_CUBE, "items": ["dirt"], "attribute_modifiers": [], "contact_damage": {
                "damage_type": "cactus", "attribute_to_source": True, "amount": {"type": "uniform", "min_inclusive": 1, "max_exclusive": 2}},
                "explosion": {"power": 2147483647, "causes_fire": False, "fuse": 2147483647}}})
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)
        ball = "@e[tag=ball,limit=1]"

        def value(what: str) -> float:
            return float(said_one(a, f"attribute {ball} minecraft:{what} get")["with"][2])
        _mob(a, "kSulfurCube", f'summon sulfur_cube {x + 5} {y} {z} {{Size:1,NoAI:1b,Tags:[ball],equipment:{{body:{{id:"minecraft:stone"}}}}}}')
        settle(a, ticks=4)
        jars = 0.6      # (minecraft:slow_bouncy, which stone is of as well)
        assert value("scale") == 2.0 and abs(value("bounciness") - (jars + 0.125)) < 1e-6, (value("scale"), value("bounciness"))
        for _ in range(3):
            run_command(a, f"damage {ball} 1 player_attack by @s")
        assert "nan" not in _entity_tag(a, ball, "Pos").lower(), _entity_tag(a, ball, "Pos")
        for _ in range(2):      # (what it leaves behind has its tag)
            run_command(a, "kill @e[type=!player]")
            settle(a, ticks=25)
        assert not of_type(a, "kSulfurCube"), a.entities
        _mob(a, "kSulfurCube", f'summon sulfur_cube {x + 5} {y} {z} {{Size:1,Tags:[ball],equipment:{{body:{{id:"minecraft:stone"}}}}}}')
        settle(a, ticks=4)
        run_command(a, f"data merge entity {ball} {{equipment:{{body:{{id:dirt}}}}}}")      # (/item puts nothing where there is a block)
        settle(a, ticks=4)
        assert value("scale") == 1.0, value("scale")
        for what, given in (("scale", "x:larger"), ("bounciness", "x:b"), ("bounciness", "slow_bouncy_add_bounciness"), ("knockback_resistance", "slow_bouncy_add_knockback_resistance")):
            said = json.dumps(run_command(a, f"attribute {ball} {what} modifier value get {given}")["said"])
            assert "commands.attribute.failed.no_modifier" in said, (given, said)
        run_command(a, f"damage {ball} 1 minecraft:in_fire")
        settle(a, ticks=5)
        fuse = int(_entity_tag(a, ball, "fuse"))
        assert 2147483647 - 40 < fuse < 2147483647, fuse
        # Behind its last tick it goes off, and the server is there still.
        run_command(a, "gamerule mob_griefing false")
        run_command(a, "tp @s ~ ~ ~400")
        run_command(a, f"data merge entity {ball} {{fuse:1}}")
        settle(a, ticks=10)
        assert "argument.entity.notfound.entity" in json.dumps(run_command(a, f"data get entity {ball} fuse")["said"])
        w.stop()


@test()
def login_whoever_is_made_is_what_there_is():
    """Wolves that nothing brings here: no pack of them is of one kind, and each is the first there is. A tadpole that grows up is the frog that comes
    here; a calf is what one of its parents is; and a /reload, whatever has been written into the files meanwhile, changes none of it."""
    with _PacksWorld() as w:
        never = [{"priority": 9, "condition": {"type": "biome", "biomes": "desert"}}]
        files = {**LOGIN_ONE_OF_EACH, "minecraft/wolf_variant/pale.json": {"assets": _GROUND_LOOKS, "baby_assets": _GROUND_LOOKS, "spawn_conditions": never}}
        _ground_pack(w.path, "p", files)
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)
        for _ in range(3):
            _mob(a, "kWolf", f"summon wolf {x + 2} {y} {z + 2}")
            assert _entity_tag(a, "@e[type=wolf,limit=1]", "variant") == '"minecraft:pale"'
            run_command(a, "kill @e[type=wolf]")
        run_command(a, f"summon tadpole {x + 2} {y} {z + 2} {{Age:23999}}")
        settle(a, ticks=5)
        assert _entity_tag(a, "@e[type=frog,limit=1]", "variant") == '"x:mine"'
        run_command(a, "kill @e[type=!player]")
        for side in (0, 1):
            run_command(a, f'summon cow {x + 3 + side} {y} {z + 2} {{variant:"x:mine",sound_variant:"x:mine",InLove:600}}')
        for _ in range(60):
            settle(a, ticks=10)
            if len(of_type(a, "kCow")) == 3:
                break
        assert _entity_tag(a, "@e[type=cow,nbt={ForcedAge:0},limit=1,sort=random]", "variant") == '"x:mine"' and len(of_type(a, "kCow")) == 3
        kinds = {_entity_tag(a, _by_uuid(e), "variant") for e in of_type(a, "kCow").values()}
        assert kinds == {'"x:mine"'}, kinds
        _ground_pack(w.path, "p", {"x/cow_variant/other.json": {**LOGIN_COW, "spawn_conditions": [{"priority": 99}]}, "x/instrument/mine.json": {}})
        _ground_read(a)
        run_command(a, "kill @e[type=!player]", 25)
        _mob(a, "kCow", f"summon cow {x + 2} {y} {z + 2}")
        assert _entity_tag(a, "@e[type=cow,limit=1]", "variant") == '"x:mine"'
        w.stop()


@test()
def login_a_song_goes_with_its_pack():
    """A jukebox plays a pack's song as the server stops. Without the pack it has the disc still, which has no song any more, and nothing plays."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"x/jukebox_song/long.json": {**LOGIN_ONE_OF_EACH["x/jukebox_song/mine.json"], "length_in_seconds": 1000}})
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)
        box = f"{x + 2} {y} {z}"
        setblock(a, (x + 2, y, z), "jukebox")
        run_command(a, f'item replace block {box} container.0 with music_disc_13[jukebox_playable="x:long"]')
        settle(a)
        assert "nothing_found" not in json.dumps(run_command(a, f"data get block {box} ticks_since_song_started")["said"])
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        a, _ = _login_in(w)
        settle(a, ticks=10)
        said = json.dumps(run_command(a, f"data get block {box} RecordItem")["said"])
        assert "music_disc_13" in said and "x:long" not in said, said
        assert not [e for e in a.level_events if e[0] == 1010], a.level_events
        w.stop()


@test()
def login_what_is_played_is_as_the_files_say():
    """A disc of a pack's song plays for as long as the file says, and is read by a comparator as it says; a horn of its instrument is heard by
    others as the sound it wrote out, takes of what it is played on, and is not to be played again before it is over."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", LOGIN_ONE_OF_EACH)
        a, _ = _login_in(w)
        b = w.srv.client()
        join(b, "Bob")
        a.expect("player_info_update")
        b.send("player_loaded")
        settle(a, b)
        x, y, z = (int(v) for v in SPAWN)
        box = f"{x + 2} {y} {z}"
        run_command(a, "tick freeze")
        setblock(a, (x + 2, y, z), "jukebox")
        run_command(a, f'item replace block {box} container.0 with music_disc_13[jukebox_playable="x:mine"]')
        song = mc.load_registry("jukebox_song")
        assert len(a.registries["minecraft:jukebox_song"]) == len(song) + 1
        # (1.51 s are 31 ticks, rounded up, and twenty more.)
        collect(a)
        played = [e for e in a.level_events if e[0] == 1010]
        assert played and played[-1][2] == len(song), a.level_events
        for ticks, plays in ((40, True), (15, False)):
            run_command(a, f"tick step {ticks}", 6)
            collect(a, ticks=ticks)
            said = json.dumps(run_command(a, f"data get block {box} ticks_since_song_started")["said"])
            assert ("nothing_found" not in said) == plays, (ticks, said)
        run_command(a, "tick unfreeze")

        run_command(a, 'item replace entity Bob weapon.mainhand with goat_horn[instrument="x:mine",damage=0,max_damage=9,max_stack_size=1]')
        run_command(a, "gamemode survival Bob")
        mode_packets(b, besides=("block_update",))
        settle(a, b)
        for again in range(2):
            heard, own = len(a.entity_sounds), len(b.entity_sounds)
            use(b, 1 + again, 0.0, 0.0)
            collect(b), settle(a, ticks=3)
            assert [s[0] for s in a.entity_sounds[heard:]] == (["x:horn"] if not again else []) and len(b.entity_sounds) == own, a.entity_sounds[heard:]
            assert _entity_tag(a, "Bob", 'SelectedItem.components."minecraft:damage"') == "2", again
        assert ("minecraft:goat_horn", 25) in b.cooldowns, b.cooldowns

        # One that breaks as it is played is gone by the time that something is not to be used again: the next one plays at once.
        run_command(a, "clear Bob")
        settle(a, b, ticks=30)
        for slot in ("weapon.mainhand", "weapon.offhand"):
            run_command(a, f'item replace entity Bob {slot} with goat_horn[instrument="x:mine",damage=0,max_damage=1,max_stack_size=1]')
        settle(a, b)
        heard, mark = len(a.entity_sounds), len(b.cooldowns)
        use(b, 5, 0.0, 0.0, 0)
        collect(b), settle(a, ticks=3)
        use(b, 6, 0.0, 0.0, 1)
        collect(b), settle(a, ticks=3)
        assert [s[0] for s in a.entity_sounds[heard:]] == ["x:horn"] * 2, a.entity_sounds[heard:]
        assert {name for name, ticks in b.cooldowns[mark:] if ticks} == {"minecraft:air"}, b.cooldowns[mark:]
        w.stop()


@test()
def login_a_mistake_in_a_file_leaves_its_entry_inert():
    """A mistake in a file of every kind: the server starts, says which, and a client is let in and told of each entry as of something it can
    read. A cow that is one of them is that still, and sounds like any other; nobody is shown its dialog."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", LOGIN_ONE_OF_EACH)
        a, _ = _login_in(w)
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, f'summon cow {x + 2} {y} {z} {{variant:"x:mine",sound_variant:"x:mine",NoAI:1b}}')
        w.stop()
        # (An empty file says too little of any of them, but of how a cow sounds: each of its sounds may be left out - the next scenario.)
        _ground_pack(w.path, "p", {path: {"hurt_sound": 5} if "cow_sound" in path else {} for path in LOGIN_ONE_OF_EACH})
        a, config = _login_in(w)
        log = w.srv.read_log()
        for (kind, name), path in zip(_login_kinds(), LOGIN_ONE_OF_EACH):
            assert config["registries"]["minecraft:" + kind][-1] == name and config["values"]["minecraft:" + kind][name], kind
            assert f"data/{path} is left out" in log, (path, log[-3000:])
        assert _entity_tag(a, "@e[type=cow,limit=1]", "variant") == '"x:mine"'
        mark = len(a.heard)
        run_command(a, "damage @e[type=cow,limit=1] 1 generic")
        assert mc.SOUND["kEntityCowHurt"] in [s[0] for s in a.heard[mark:]], a.heard[mark:]
        run_command(a, "kill @e[type=cow]")
        run_command(a, "dialog show @s x:mine")
        assert a.dialog_log == [], a.dialog_log
        # Nobody comes as what is wrong.
        e = _mob(a, "kCow", f"summon cow {x + 2} {y} {z + 2}")
        assert _login_variant(a, e, mc.COW_DATA) is None, e.data
        w.stop()


@test()
def login_a_cow_whose_sounds_are_left_out_is_silent():
    """CowSoundVariant.CODEC, 26.4: each of its sounds is an optionalFieldOf. A file that says none of them is no mistake: a client is told
    of it as it is, and a cow of that kind is hurt and killed without a word."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"x/cow_sound_variant/mute.json": {}})
        a, config = _login_in(w)
        assert config["registries"]["minecraft:cow_sound_variant"][-1] == "x:mute"
        assert config["values"]["minecraft:cow_sound_variant"] == {"x:mute": {}}, config["values"]["minecraft:cow_sound_variant"]
        assert "is left out" not in w.srv.read_log()
        x, y, z = (int(v) for v in SPAWN)
        for voice, says in (("x:mute", []), ("minecraft:classic", [mc.SOUND["kEntityCowHurt"], mc.SOUND["kEntityCowDeath"]])):
            run_command(a, f'summon cow {x + 2} {y} {z} {{sound_variant:"{voice}",NoAI:1b,Silent:0b}}')
            mark = len(a.heard)
            run_command(a, "damage @e[type=cow,limit=1] 1 generic")
            run_command(a, "kill @e[type=cow]")
            heard = [s[0] for s in a.heard[mark:]]
            assert [s for s in heard if s in (mc.SOUND["kEntityCowHurt"], mc.SOUND["kEntityCowDeath"])] == says, (voice, heard)
        w.stop()


@test()
def login_words_are_told_as_the_type_says():
    """A pack puts another `say_command` in the place of the jar's: the log has a player's words as that says, and a client is told how to show
    them."""
    with _PacksWorld() as w:
        words = {"translation_key": "%s, says %s", "parameters": ["content", "sender"], "style": {"color": "red"}}
        _ground_pack(w.path, "p", {"minecraft/chat_type/say_command.json": {"chat": words, "narration": words}})
        a, config = _login_in(w)
        assert config["values"]["minecraft:chat_type"] == {"minecraft:say_command": {"chat": words, "narration": words}}, config["values"]["minecraft:chat_type"]
        a.send("chat_command", mc.mc_str("say hello"))
        settle(a)
        w.srv.wait_log("hello, says Alice")
        w.stop()
