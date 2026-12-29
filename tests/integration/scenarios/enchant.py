# SPDX-License-Identifier: GPL-3.0-or-later
# What the enchantments of a data pack do (docs/conventions/data-packs.md, "What an enchantment does"): what a hit is worth, what is done to
# whom it hits, where whoever wears one goes - and where it ends. What a vanilla server makes of each component and each effect is compared by
# tools/vanilla/record_steps/enchant.py.


def _enchant(effects: dict, slots: tuple = ("any",), **more) -> dict:
    return {"description": "Mine", "supported_items": "#minecraft:swords", "weight": 1, "max_level": 5, "min_cost": {"base": 1, "per_level_above_first": 0},
            "max_cost": {"base": 50, "per_level_above_first": 0}, "anvil_cost": 1, "slots": list(slots), "effects": effects, **more}


def _enchant_after(effect: dict, enchanted: str = "attacker", affected: str = "victim", **more) -> dict:
    return {"post_attack": [{"enchanted": enchanted, "affected": affected, "effect": effect, **more}]}


ENCHANT_THIRD = {"type": "damage_entity", "min_damage": 3, "max_damage": 3, "damage_type": "x:mine"}
ENCHANT_STILL = NO_SPEED_ATTRIBUTE + ',{id:"minecraft:knockback_resistance",base:1d}'
ENCHANT_TYPE = {"message_id": "mine", "scaling": "never", "exhaustion": 0, "effects": "freezing"}


def _enchant_world(w: _PacksWorld, files: dict, blocks: list | None = None, **args) -> tuple:
    """A server on a world with this pack, and an operator on it who survives and stands still, with nothing in their hands."""
    _ground_pack(w.path, "p", files, blocks)
    c = w.start(**args).client()
    config = join(c, "Alice")["config"]
    c.send("player_loaded")
    settle(c)
    make_op(w.srv, c, "Alice")
    run_command(c, "gamerule natural_health_regeneration false")
    return c, config


def _enchant_pig(a: Client, more: str = ""):
    """A pig of two hundred points that stands a block and a half east of the spawn."""
    x, y, z = SPAWN
    return _mob(a, "kPig", f'summon pig {x + 1.5} {y} {z} {{Tags:["it"],Health:200f,attributes:[{{id:"minecraft:max_health",base:200d}},{ENCHANT_STILL}]{more}}}')


def _enchant_holds(a: Client, stack: str, slot: str = "weapon.mainhand") -> None:
    run_command(a, f"item replace entity @s {slot} with {stack}")
    collect(a, 24)              # (an arm that holds something else has to rest)


def _enchant_hits(a: Client, target: int) -> None:
    a.send_together(("attack", varint(target)), ("punch",))
    collect(a, 4)


def _enchant_so(a: Client, asks: str) -> bool:
    """`/execute if ...`, answered. (What is not so is said in red: its words are within it.)"""
    got = said_one(a, "execute if " + asks)
    assert "translate" in got or got["extra"][0]["translate"] == "commands.execute.conditional.fail", got
    return "translate" in got


def _enchant_health(a: Client, selector: str = "@e[tag=it,limit=1]") -> float:
    return float(_entity_tag(a, selector, "Health").rstrip("f"))


@test()
def enchant_a_hit_does_what_the_pack_says():
    """A weapon's enchantment adds to a hit by its level, but for whom its requirement leaves out; behind the hit its victim is hurt again by the
    pack's own type of damage - which a client is told by the number it has -, whoever hit is given an effect, and a function is run as
    the victim, where that stands. A stick without it does none of it, and an enchantment for another slot does nothing in the hand."""
    pigs = {"type": "entity_properties", "entity": "this", "predicate": {"entity_type": "minecraft:pig"}}
    effects = {"damage": [{"effect": {"type": "add", "value": {"type": "linear", "base": 2, "per_level_above_first": 3}}, "requirements": pigs},
                          {"effect": {"type": "add", "value": 100}, "requirements": {"type": "inverted", "term": pigs}}],
               "post_attack": [{"enchanted": "attacker", "affected": "victim", "effect": {"type": "run_function", "function": "x:hit"}},
                               {"enchanted": "attacker", "affected": "attacker", "effect": {"type": "apply_mob_effect", "to_apply": "speed", "min_duration": 9, "max_duration": 9,
                                                                                         "min_amplifier": 2, "max_amplifier": 2}},
                               {"enchanted": "victim", "affected": "victim", "effect": {"type": "ignite", "duration": 9}}]}
    files = {"x/enchantment/bites.json": _enchant(effects), "x/enchantment/feet.json": _enchant(_enchant_after({"type": "ignite", "duration": 9}), slots=("feet",)),
             "x/enchantment/again.json": _enchant({"damage_protection": [], **_enchant_after(ENCHANT_THIRD)}), "x/damage_type/mine.json": ENCHANT_TYPE,
             "x/function/hit.mcfunction": ["tag @s add hit", "scoreboard players add n n 1", "summon marker ~ ~ ~ {Tags:[here]}"]}
    with _PacksWorld() as w:
        a, config = _enchant_world(w, files, gamemode="survival")
        assert config["values"]["minecraft:enchantment"]["x:bites"]["effects"]["damage"][1]["effect"]["value"] in (100, 100.0), config["values"]["minecraft:enchantment"]
        assert config["registries"]["minecraft:damage_type"][-1] == "x:mine" and config["values"]["minecraft:damage_type"]["x:mine"]["effects"] == "freezing"
        assert "does not read yet" not in w.srv.read_log()
        run_command(a, "scoreboard objectives add n dummy")
        pig = _enchant_pig(a)
        took = []
        for stack in ("stick", 'stick[enchantments={"x:bites":1}]', 'stick[enchantments={"x:bites":3}]', 'stick[enchantments={"x:feet":1}]'):
            _enchant_holds(a, stack)
            before = _enchant_health(a)
            _enchant_hits(a, pig.id)
            took.append(before - _enchant_health(a))
        assert took == [1.0, 3.0, 9.0, 1.0], took
        assert _packs_score(a, "n") == 2 and "hit" in _entity_tag(a, "@e[tag=it,limit=1]", "Tags")
        assert _entity_tag(a, "@e[tag=here,limit=1]", "Pos[0]") == _entity_tag(a, "@e[tag=it,limit=1]", "Pos[0]")
        assert (_entity_tag(a, "@s", 'active_effects[0].id'), _entity_tag(a, "@s", "active_effects[0].amplifier")) == ('"minecraft:speed"', "2b")
        assert int(_entity_tag(a, "@e[tag=it,limit=1]", "Fire").rstrip("s")) <= 0, "what is for the victim's own stacks was run off the weapon"

        run_command(a, "tag @e[tag=it] add old")
        _enchant_holds(a, 'stick[enchantments={"x:again":1}]')
        before, mark = _enchant_health(a), len(a.damage_events)
        _enchant_hits(a, pig.id)
        assert before - _enchant_health(a) == 3.0, "one point, and what three is more: it is within the cooldown of the hit"
        types = [e[1] for e in a.damage_events[mark:] if e[0] == pig.id]
        assert types == [mc.DAMAGE_TYPE["minecraft:player_attack"]], (types, "of a hit within another's cooldown nobody is told")
        settle(a, ticks=24)
        run_command(a, "damage @e[tag=it,limit=1] 5 x:mine")
        settle(a, ticks=24)
        assert a.damage_events[-1][1] == len(mc.DAMAGE_TYPE), a.damage_events[-1]
        w.stop()


@test()
def enchant_one_of_the_jars_is_what_a_pack_makes_of_it():
    """A pack's `sharpness` is another: a sword with it hits as one without, and is on fire with every hit. The jar's `smite`, which nobody has
    touched, adds what it always did - though the hook asks the files now. A filter takes `knockback` away, and the pack says the two tags
    without it that name it - else they were none, and the server would not start -: no stack has it any more. (Two loot tables of the jar's name
    it as well. They are left out and named, where a vanilla server does not start.)"""
    left = [name for name in ENCHANTMENT if name != "minecraft:knockback"]
    treasure = {"minecraft:" + name for name in ("binding_curse", "vanishing_curse", "frost_walker", "mending", "soul_speed", "swift_sneak", "wind_burst")}
    files = {"minecraft/enchantment/sharpness.json": _enchant(_enchant_after({"type": "ignite", "duration": 5})),
             "minecraft/tags/enchantment/tooltip_order.json": {"replace": True, "values": left},
             "minecraft/tags/enchantment/non_treasure.json": {"replace": True, "values": [name for name in left if name not in treasure]}}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, ["^enchantment/knockback"], gamemode="survival")
        x, y, z = SPAWN
        took = {}
        for name, stack in (("plain", "stick"), ("sharpness", "stick[enchantments={sharpness:5}]"), ("smite", "stick[enchantments={smite:2}]")):
            husk = _mob(a, "kHusk", f'summon husk {x + 1.5} {y} {z} {{Tags:["it"],Health:200f,attributes:[{{id:"minecraft:max_health",base:200d}},{{id:"minecraft:armor",base:0d}},{ENCHANT_STILL},'
                        '{id:"minecraft:attack_damage",base:0d}]}')
            _enchant_holds(a, stack)
            before = _enchant_health(a)
            _enchant_hits(a, husk.id)
            took[name] = (before - _enchant_health(a), int(_entity_tag(a, "@e[tag=it,limit=1]", "Fire").rstrip("s")) > 0)
            run_command(a, "kill @e[tag=it]")
        assert took == {"plain": (1.0, False), "sharpness": (1.0, True), "smite": (6.0, False)}, took
        said = run_command(a, "give @s stick[enchantments={knockback:2}]")["said"]
        assert "commands.give" not in json.dumps(said), said
        w.stop()


@test()
def enchant_a_filter_that_takes_what_the_jar_goes_by_stops_the_start():
    """A filter takes `knockback` away and nothing else: a tag that names it is none, and what a mob's things are enchanted with is that tag. No
    pack says what that file does, so the server does not start, and says which file it is. (Vanilla does not either.)"""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {}, ["^enchantment/knockback"])
        try:
            w.start()
        except RuntimeError as e:
            said = str(e)
            assert "server exited with 1" in said and "Failed to load the data packs: data/minecraft/enchantment_provider/mob_spawn_equipment.json of vanilla" in said, said[-2000:]
        else:
            raise AssertionError("it started")


@test()
def enchant_a_blast_loses_nothing_of_what_drops_by_twenties():
    """What a blast's blocks drop is gathered in stacks of sixteen. Of one that dropped as twenty the four too many go over into what
    comes behind it (ItemEntity.merge with a limit of 16: its delta is below nought then), and are not lost."""
    twenty = _loot_one("minecraft:stick", modifier={"type": "minecraft:set_count", "count": 20})
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, {"minecraft/loot_table/blocks/dirt.json": twenty})
        x, y, z = (math.floor(v) for v in SPAWN)
        run_command(a, "scoreboard objectives add n dummy")
        run_command(a, "gamerule tnt_explosion_drop_decay false")
        run_command(a, f"fill {x + 1} {y + 20} {z} {x + 4} {y + 20} {z} dirt")
        run_command(a, f"summon tnt {x + 3} {y + 22} {z + 0.5} {{fuse:1,NoGravity:1b}}")
        collect(a, 5)
        run_command(a, "scoreboard players set gone n 0")
        for i in range(1, 5):
            run_command(a, f"execute if block {x + i} {y + 20} {z} air run scoreboard players add gone n 1")
        assert _packs_score(a, "gone") == 4, _packs_score(a, "gone")
        run_command(a, "execute as @e[type=item] store result score @s n run data get entity @s Item.count")
        run_command(a, "scoreboard players set all n 0")
        run_command(a, "scoreboard players operation all n += @e[type=item] n")
        assert _packs_score(a, "all") == 80, (_packs_score(a, "all"), "four times twenty")
        w.stop()


@test()
def enchant_where_its_wearer_goes():
    """Boots whose wearer is stronger on gold: the attribute comes as it steps there and goes as it leaves, or takes them off; a function runs
    once, as it begins. And what has `tick` runs its function with every tick of a pig that rests, wherever it holds it."""
    gold = {"type": "entity_properties", "entity": "this", "predicate": {"stepping_on": {"block": {"blocks": "minecraft:gold_block"}}}}
    begins = {"type": "all_of", "terms": [gold, {"type": "enchantment_active_check", "active": False}]}
    walks = {"location_changed": [{"effect": {"type": "attribute", "id": "x:strong", "attribute": "max_health", "amount": 6, "operation": "add_value"}, "requirements": gold},
                                  {"effect": {"type": "run_function", "function": "x:begins"}, "requirements": begins}]}
    files = {"x/enchantment/walks.json": _enchant(walks, slots=("feet",)), "x/enchantment/ticks.json": _enchant({"tick": [{"effect": {"type": "run_function", "function": "x:ticks"}}]}),
             "x/function/begins.mcfunction": ["scoreboard players add begun n 1"], "x/function/ticks.mcfunction": ["scoreboard players add @s n 1"]}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, "scoreboard objectives add n dummy")
        run_command(a, "scoreboard players set begun n 0")
        run_command(a, f"fill {x + 3} {y - 1} {z - 1} {x + 4} {y - 1} {z + 1} gold_block")
        _enchant_holds(a, 'iron_boots[enchantments={"x:walks":1}]', "armor.feet")

        def most() -> float:
            return said_one(a, "attribute @s max_health get")["with"][-1]
        seen = []
        for at in (0, 3, 4, 7, 3):
            a.send("move_player_pos", struct.pack(">dddB", x + at + 0.5, y, z + 0.5, 1))
            settle(a, ticks=8)
            seen.append(most())
        assert seen == [20.0, 26.0, 26.0, 20.0, 26.0], seen
        assert _packs_score(a, "begun") == 2, _packs_score(a, "begun")
        run_command(a, "item replace entity @s armor.feet with air")
        settle(a, ticks=8)
        assert most() == 20.0

        run_command(a, f'summon pig {x + 2} {y} {z + 2} {{NoAI:0b,Tags:["it"],{NO_SPEED},equipment:{{chest:{{id:"stick",components:{{enchantments:{{"x:ticks":1}}}}}}}}}}')
        run_command(a, "tick freeze")

        def ticked() -> int:
            return run_command(a, "scoreboard players get @e[tag=it,limit=1] n")["said"][0]["with"][1]
        first = ticked()
        step_game(a, 60)
        assert ticked() - first == 60, (first, ticked())
        w.stop()


@test()
def enchant_a_shot_carries_what_its_bow_says():
    """An arrow of a pack's bow goes off where it hits a block, at the pack's say: what is there is gold behind it. It knows who shot it, burns
    from the moment it is there, and what it hits is asked for the bow's `post_attack`; and thorns answer it, as they answer a blade."""
    here = {"type": "replace_block", "block_state": {"type": "simple", "state": {"id": "gold_block"}}}
    files = {"x/enchantment/gilds.json": _enchant({"hit_block": [{"effect": here}], "projectile_spawned": [{"effect": {"type": "run_function", "function": "x:shot"}}],
                                                   **_enchant_after({"type": "apply_mob_effect", "to_apply": "glowing", "min_duration": 5, "max_duration": 5, "min_amplifier": 0, "max_amplifier": 0})}),
             "x/function/shot.mcfunction": ["tag @s add shot", "execute on origin run tag @s add archer"]}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, f"setblock {x + 5} {y + 1} {z} stone")
        _enchant_holds(a, 'bow[enchantments={"x:gilds":1}]')
        run_command(a, "give @s arrow 9")

        def shoot(pitch: float = 0.0) -> None:
            a.send("move_player_rot", struct.pack(">ffB", -90.0, pitch, 1))
            a.send("use_item", varint(0) + varint(1) + struct.pack(">ff", -90.0, pitch))
            collect(a, 24)
            action(a, 6)        # (RELEASE_USE_ITEM)
            collect(a, 24)
        shoot()
        assert _enchant_so(a, f"block {x + 5} {y + 1} {z} gold_block")
        assert "archer" in _entity_tag(a, "@s", "Tags") and "shot" in _entity_tag(a, "@e[type=arrow,limit=1]", "Tags")
        run_command(a, "kill @e[type=arrow]")
        run_command(a, f"setblock {x + 5} {y + 1} {z} air")
        zombie = _mob(a, "kHusk", f'summon husk {x + 4.5} {y} {z} {{Tags:["it"],Health:200f,equipment:{{chest:{{id:"iron_chestplate",components:{{enchantments:{{thorns:7}}}}}}}},'
                      f'attributes:[{{id:"minecraft:max_health",base:200d}},{NO_SPEED_ATTRIBUTE}]}}')
        health = a.health
        shoot(5.0)
        assert "glowing" in _entity_tag(a, "@e[tag=it,limit=1]", "active_effects[0].id"), zombie.data
        assert a.health < health and a.damage_events[-1][1] == mc.DAMAGE_TYPE["minecraft:thorns"], (a.health, a.damage_events[-1:])
        w.stop()


@test()
def enchant_what_it_does_has_an_end():
    """A pack of somebody who wants the server to stand still: with every tick a thousand blasts as wide as a float has them, disks as wide as
    an int, pushes past every world, and functions without end. The server ticks on, says once that not all of it is done, and a hit is
    worth what it was. Numbers that are none do nothing to it. Whoever is in the middle of it may leave."""
    blast = {"type": "explode", "radius": 1e9, "block_interaction": "none", "small_particle": {"type": "flame"}, "large_particle": {"type": "flame"}, "sound": "block.bell.use",
             "damage_type": "explosion", "knockback_multiplier": 1e30}
    disk = {"type": "replace_disk", "radius": 2e9, "height": -2e9, "block_state": {"type": "simple", "state": {"id": "stone"}}, "predicate": {"type": "matching_blocks", "blocks": "bedrock"}}
    aside = {**disk, "offset": [1000, 0, 0]}        # (all of it is farther from where it stands than its radius)
    push = {"type": "apply_impulse", "direction": [1e300, 1e300, 1e9], "coordinate_scale": [1, 1, 1], "magnitude": 1e30}
    none = {"type": "exponent", "base": -1, "power": 0.5}
    ticks = {"blasts": [blast] * 1000, "disks": [disk] * 50 + [aside] * 2000, "throws": [push, {"type": "summon_entity", "entity": "armor_stand"}] * 20, "calls": [{"type": "run_function", "function": "x:calls"}] * 200}
    files = {**{f"x/enchantment/{name}.json": _enchant({"tick": [{"effect": {"type": "all_of", "effects": what}}]}) for name, what in ticks.items()},
             "x/enchantment/none.json": _enchant({what: [{"effect": {"type": "set", "value": none}}] for what in ("damage_protection", "armor_effectiveness", "knockback", "item_damage")}),
             "x/function/calls.mcfunction": ["scoreboard players add n n 1"] * 3000}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files)
        run_command(a, "scoreboard objectives add n dummy")
        run_command(a, "gamerule max_command_sequence_length 1000")
        b = w.srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        a.expect("player_info_update")
        settle(a, b)
        run_command(a, 'item replace entity Bob weapon.offhand with stick[enchantments={"x:calls":1}]')
        settle(a, b, ticks=10)
        b.close()
        x, y, z = SPAWN
        for name in ("blasts", "disks", "throws"):
            run_command(a, f'summon pig {x + 3} {y} {z} {{NoGravity:1b,Invulnerable:1b,equipment:{{chest:{{id:"stick",components:{{enchantments:{{"x:{name}":1}}}}}}}}}}')
            collect(a, 10)
        assert w.srv.read_log().count("takes more than there is for it in a tick") == 1, w.srv.read_log()[-3000:]
        assert 999 <= _packs_score(a, "n") and _packs_score(a, "n") % 999 == 0, "a function is cut where max_command_sequence_length says: it is one of a thousand itself"
        run_command(a, "kill @e[type=!player]")
        collect(a, 30)
        run_command(a, f"tp @s {x} {y} {z} -90 0")
        change_mode(a, "gamemode survival")
        pig = _enchant_pig(a, ',equipment:{chest:{id:"stick",components:{enchantments:{"x:none":1}}}}')
        _enchant_holds(a, 'stick[enchantments={"x:none":1}]')
        before = _enchant_health(a)
        _enchant_hits(a, pig.id)
        assert before - _enchant_health(a) == 1.0
        w.stop()


def _enchant_with(*names: str, item: str = "stick", **jars: int) -> str:
    """An item that has these of the pack's, and these of the jar's by their levels."""
    all_ = {**{f"x:{name}": 1 for name in names}, **jars}
    return f'{item}[enchantments={{{",".join(json.dumps(k) + ":" + str(v) for k, v in all_.items())}}}]'


def _enchant_wears(slot: str, *names: str, item: str = "stick") -> str:
    """...as what a mob is summoned with."""
    return f'equipment:{{{slot}:{{id:"{item}",components:{{enchantments:{{{",".join(json.dumps("x:" + name) + ":1" for name in names)}}}}}}}}}'


@test()
def enchant_the_jars_own_go_on_where_a_packs_end():
    """Somebody's boots do more with every tick than anybody's may. What the jar says of their protection holds all the same, though the pack has
    one of that kind as well; and somebody else's weapon has all that the pack says of it."""
    pigs = {"type": "entity_properties", "entity": "this", "predicate": {"entity_type": "minecraft:pig"}}
    disk = {"type": "replace_disk", "radius": 60, "height": 1, "block_state": {"type": "simple", "state": {"id": "stone"}}, "predicate": {"type": "matching_blocks", "blocks": "bedrock"}}
    files = {"x/enchantment/heavy.json": _enchant({"tick": [{"effect": {"type": "all_of", "effects": [disk] * 40}}]}),
             "x/enchantment/keeps.json": _enchant({"damage_protection": [{"effect": {"type": "add", "value": 0}}]}),
             "x/enchantment/bites.json": _enchant({"damage": [{"effect": {"type": "add", "value": 2}, "requirements": pigs}]})}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        b = w.srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        a.expect("player_info_update")
        settle(a, b)

        def lost() -> float:
            run_command(a, "effect give Bob instant_health 1 9")
            settle(a, b, ticks=24)
            assert _entity_tag(a, "Bob", "Health") == "20.0f"
            run_command(a, "damage Bob 10 generic")
            return 20.0 - float(_entity_tag(a, "Bob", "Health").rstrip("f"))
        run_command(a, "item replace entity Bob armor.feet with " + _enchant_with("keeps", item="iron_boots", protection=4))
        assert abs(lost() - 8.4) < 1e-4, "sixteen of a hundred less"
        run_command(a, "item replace entity Bob armor.feet with " + _enchant_with("keeps", "heavy", item="iron_boots", protection=4))
        settle(a, b, ticks=20)
        assert "takes more than there is for it in a tick" in w.srv.read_log()
        for _ in range(3):
            assert abs(lost() - 8.4) < 1e-4, "Bob's boots have nothing left for themselves, and protection is none of theirs"
        pig = _enchant_pig(a)
        _enchant_holds(a, _enchant_with("bites"))
        before = _enchant_health(a)
        _enchant_hits(a, pig.id)
        assert before - _enchant_health(a) == 3.0, "what Bob wears takes nothing from Alice"
        w.stop()


@test()
def enchant_a_dragon_hits_with_the_weapon_it_had():
    """Whom a dragon hits answers with half a hundred skeletons: where every mob's things lie is another place behind that. What the
    dragon's own stick does to who was hit is done all the same."""
    files = {"x/enchantment/calls.json": _enchant(_enchant_after({"type": "all_of", "effects": [{"type": "summon_entity", "entity": "skeleton"}] * 60}, "victim", "victim")),
             "x/enchantment/marks.json": _enchant(_enchant_after({"type": "apply_mob_effect", "to_apply": "glowing", "min_duration": 60, "max_duration": 60, "min_amplifier": 0, "max_amplifier": 0}))}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files)
        x, y, z = SPAWN
        run_command(a, "tick freeze")
        run_command(a, "difficulty normal")
        run_command(a, "tp @s ~ ~ ~20")
        _dragon(a, x, y + 19, z + 6.5, _enchant_wears("mainhand", "marks"))
        step_game(a, 1)
        run_command(a, f'summon husk {x + 1} {y + 19} {z + 1.5} {{Tags:["it"],NoGravity:1b,Silent:1b,Health:20f,{_enchant_wears("chest", "calls")}}}')
        step_game(a, 1)
        assert said_one(a, "execute if entity @e[type=skeleton]")["with"][0] >= 40
        assert _entity_tag(a, "@e[tag=it,limit=1]", "active_effects[0].id") == '"minecraft:glowing"'
        w.stop()


@test()
def enchant_a_mob_is_itself_behind_a_blow_that_did_nothing():
    """A bear hits who cannot be hurt, and its stick blows up what lies about and puts somebody else there: the bear is not where it was among
    the entities. It is the bear that is on all fours again behind its blow, and nobody else."""
    blast = {"type": "explode", "radius": 1, "block_interaction": "none", "small_particle": {"type": "flame"}, "large_particle": {"type": "flame"}, "sound": "block.bell.use",
             "damage_type": "explosion", "knockback_multiplier": 0}
    glows = {"type": "entity_properties", "entity": "this", "predicate": {"effects": {"minecraft:glowing": {}}}}
    files = {"x/enchantment/clears.json": _enchant({"post_piercing_attack": [{"requirements": glows, "effect": {"type": "all_of", "effects": [blast, {"type": "summon_entity", "entity": "armor_stand"}]}}]}),
             "x/enchantment/safe.json": _enchant({"damage_immunity": [{"effect": {}}]})}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = SPAWN
        run_command(a, "tick freeze")
        run_command(a, "difficulty normal")
        run_command(a, "item replace entity @s armor.chest with " + _enchant_with("safe", item="iron_chestplate"))
        step_game(a, 24)        # (a MeleeAttackGoal looks for the first time then)
        run_command(a, f'summon item {x + 2} {y} {z} {{Item:{{id:"stick"}},PickupDelay:32767}}')
        bear = _mob(a, "kPolarBear", f'summon polar_bear {x + 1.5} {y} {z} {{{NO_SPEED},{_hurt_by("Alice")},Tags:["it"],{_enchant_wears("mainhand", "clears")}}}')

        def standing() -> bool:
            return a.entities[bear.id].data.get(mc.POLAR_BEAR_DATA["kStanding"]) == (mc.SERIALIZER["kBoolean"], True)
        for _ in range(40):
            step_game(a, 1)
            if standing():
                break
        assert standing()           # (ten ticks before its second blow)
        run_command(a, "effect give @e[tag=it] glowing 60")
        for _ in range(12):
            assert standing()
            step_game(a, 1)
            if of_type(a, "kArmorStand"):
                break
        assert not of_type(a, "kItem") and len(of_type(a, "kArmorStand")) == 1 and a.health == 20.0, (a.entities, a.health)
        assert not standing(), "somebody else was put on all fours"
        w.stop()


def _enchant_one(which: str, effect: dict, **more) -> dict:
    """An enchantment that has this component and no other: with it the game asks a hook of it, or nothing comes of it."""
    return _enchant({which: [{"effect": effect, **more}]})


def _enchant_add(value: float) -> dict:
    return {"type": "add", "value": value}


def _enchant_set(value: float) -> dict:
    return {"type": "set", "value": value}


@test()
def enchant_what_is_at_work_goes_with_its_wearer():
    """Boots that give health on such ground: who goes to another dimension has it no more there, for there is no such ground, and who dies has
    none of it. A `/reload` that says the ground is another is in force with the next step."""
    good = {"type": "entity_properties", "entity": "this", "predicate": {"stepping_on": {"block": {"blocks": "#x:good"}}}}
    walks = {"location_changed": [{"effect": {"type": "attribute", "id": "x:strong", "attribute": "max_health", "amount": 6, "operation": "add_value"}, "requirements": good}]}
    files = {"x/enchantment/walks.json": _enchant(walks, slots=("feet",)), "x/tags/block/good.json": {"values": ["gold_block"]}}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, f"setblock {x + 1} {y - 1} {z} gold_block")
        run_command(a, f"setblock {x + 2} {y - 1} {z} diamond_block")

        def steps(*dx: int) -> list:
            """Her health at the most, at each of these places."""
            got = []
            for at in dx:
                a.send("move_player_pos", struct.pack(">dddB", x + at + 0.5, y, z + 0.5, 1))
                settle(a, ticks=6)
                got.append(said_one(a, "attribute @s max_health get")["with"][-1])
            return got
        boots = 'iron_boots[enchantments={"x:walks":1}]'
        _enchant_holds(a, boots, "armor.feet")
        assert steps(0, 1, 2, 1) == [20.0, 26.0, 20.0, 26.0]
        cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 100 8.5")
        settle(a, ticks=8)
        assert said_one(a, "attribute @s max_health get")["with"][-1] == 20.0
        cross_over(a, f"execute in minecraft:overworld run tp @s {x}.5 {y} {z}.5")
        settle(a, ticks=8)
        assert steps(0, 1) == [20.0, 26.0]
        run_command(a, "kill @s")
        come_back(a)
        settle(a, ticks=8)
        assert said_one(a, "attribute @s max_health get")["with"][-1] == 20.0
        run_command(a, "kill @e[type=!player]")
        _enchant_holds(a, boots, "armor.feet")
        assert steps(0, 1) == [20.0, 26.0]
        _ground_pack(w.path, "p", {**files, "x/tags/block/good.json": {"values": ["diamond_block"]}})
        _ground_read(a)
        assert steps(2, 1, 0) == [26.0, 20.0, 20.0]
        w.stop()


@test()
def enchant_each_hook_of_a_hit():
    """One component of a pack's each, and none of the others: what keeps damage off, and all of it; what a mace adds for its fall, what throws,
    what armor is worth, how a sword wears, what is given to whoever wears it. Each beside the same without it."""
    files = {f"x/enchantment/{which}.json": _enchant_one(which, effect) for which, effect in (
        ("damage_protection", _enchant_add(25)), ("damage_immunity", {}), ("smash_damage_per_fallen_block", _enchant_add(3)), ("knockback", _enchant_add(3)),
        ("armor_effectiveness", _enchant_set(0)), ("item_damage", _enchant_add(2)))}
    files["x/enchantment/attributes.json"] = _enchant({"attributes": [{"id": "x:hard", "attribute": "armor", "amount": 3, "operation": "add_value"}]})
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = SPAWN

        def wears(*names: str) -> tuple:
            """What ten points take of her in this, and what armor it is."""
            run_command(a, "effect give @s instant_health 1 9")
            _enchant_holds(a, _enchant_with(*names, item="iron_chestplate") if names else "iron_chestplate", "armor.chest")
            run_command(a, "damage @s 10 generic")
            return 20.0 - _enchant_health(a, "@s"), said_one(a, "attribute @s armor get")["with"][-1]
        assert [wears(), wears("damage_protection"), wears("damage_immunity"), wears("attributes")] == [(10.0, 6.0), (2.0, 6.0), (0.0, 6.0), (10.0, 9.0)]
        run_command(a, "item replace entity @s armor.chest with air")
        run_command(a, "tp @s ~ ~ ~ -90 0")         # (an enchantment throws the way she looks)

        def hits(stack: str, armor: float = 0.0, up: float = 0.0) -> tuple:
            """What it takes of a pig, and how far that is thrown."""
            pig = _mob(a, "kPig", f'summon pig {x + 1.5} {y} {z} {{Tags:["it"],Health:200f,attributes:[{{id:"minecraft:max_health",base:200d}},{NO_SPEED_ATTRIBUTE},{{id:"minecraft:armor",base:{armor}d}}]}}')
            _enchant_holds(a, stack)
            if up:
                collect(a, 16)      # (a mace takes a second and two thirds)
                for height, stands in ((up, 0), (0.5, 0)):
                    a.send("move_player_pos", struct.pack(">dddB", x, y + height, z, stands))
                    settle(a, ticks=1)
            _enchant_hits(a, pig.id)
            a.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
            settle(a, ticks=16)
            got = 200.0 - _enchant_health(a), float(_entity_tag(a, "@e[tag=it,limit=1]", "Pos[0]").rstrip("d")) - x - 1.5
            run_command(a, "kill @e[tag=it]")
            settle(a, ticks=24)
            return got
        plain, thrown = hits("stick"), hits(_enchant_with("knockback"))
        assert plain[0] == thrown[0] == 1.0 and thrown[1] > plain[1] + 1.0, (plain, thrown)
        assert hits("stick", 20.0)[0] < 0.5 and hits(_enchant_with("armor_effectiveness"), 20.0)[0] == 1.0
        assert (hits("mace", up=2.5)[0], hits(_enchant_with("smash_damage_per_fallen_block", item="mace"), up=2.5)[0]) == (21.0, 30.0)
        for stack, worn in (("iron_sword", 1), (_enchant_with("item_damage", item="iron_sword"), 3)):
            hits(stack)
            assert _entity_tag(a, "@s", 'SelectedItem.components."minecraft:damage"') == str(worn), stack
        w.stop()


@test()
def enchant_each_hook_of_a_death():
    """What somebody who kills makes of what is left: a piece that would fall once in a thousand times, and what is worth nothing. Of a player who
    dies as well as of a mob (LivingEntity.dropExperience)."""
    files = {"x/enchantment/drops.json": _enchant({"equipment_drops": [{"enchanted": "attacker", "effect": _enchant_set(1)}]}),
             "x/enchantment/worth.json": _enchant_one("mob_experience", _enchant_set(20))}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = SPAWN

        def kills(name: str) -> None:
            husk = _mob(a, "kHusk", f'summon husk {x + 1.5} {y} {z} {{NoAI:1b,Health:0.1f,DeathLootTable:"minecraft:empty",equipment:{{chest:{{id:"diamond_chestplate"}}}},drop_chances:{{chest:0.0001f}}}}')
            _enchant_holds(a, _enchant_with(name))
            _enchant_hits(a, husk.id)
        kills("drops")
        assert [e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()] == [I["kDiamondChestplate"]]
        run_command(a, "kill @e[type=!player]")
        settle(a, ticks=24)

        def points() -> int:
            """What she has picked up."""
            for _ in range(30):         # (an orb at a time, and each has to come)
                collect(a, 4)
                if not of_type(a, "kExperienceOrb"):
                    break
            had = [said_one(a, f"experience query @s {what}")["with"][1] for what in ("levels", "points")]
            for what in ("levels", "points"):
                run_command(a, f"experience set @s 0 {what}")
            return had[0]
        kills("worth")
        assert points() == 2        # (twenty points: sixteen for two levels)
        b = w.srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        a.expect("player_info_update")
        settle(a, b)
        run_command(a, f"tp Bob {x + 1.5} {y} {z}")
        run_command(a, "damage Bob 19.5 generic")
        collect(a, 24)
        _enchant_hits(a, b.entity_id)
        assert points() == 2, "Bob has no level, and is worth nothing by himself"
        w.stop()


@test()
def enchant_each_hook_of_a_shot():
    """A bow that takes no arrow, one whose arrow goes through two; a crossbow that shoots three, so wide apart; one that is drawn in a quarter
    of a second, and one that is heard as it is drawn."""
    files = {f"x/enchantment/{which}.json": _enchant_one(which, effect) for which, effect in (
        ("ammo_use", _enchant_set(0)), ("projectile_piercing", _enchant_add(2)), ("projectile_count", _enchant_add(2)), ("projectile_spread", _enchant_add(20)))}
    files["x/enchantment/time.json"] = _enchant({"crossbow_charge_time": _enchant_set(0.25)})
    files["x/enchantment/sounds.json"] = _enchant({"crossbow_charging_sounds": [{"start": "block.bell.use"}]})
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")

        def draws(stack: str, ticks: int) -> None:
            """Five arrows and this in her hand, and the right button for so long."""
            for line in ("kill @e[type=arrow]", "clear @s", "give @s arrow 5"):
                run_command(a, line)
            run_command(a, "item replace entity @s container.0 with air")
            run_command(a, "item replace entity @s container.9 with arrow 5")
            _enchant_holds(a, stack)
            a.send("use_item", varint(0) + varint(1) + struct.pack(">ff", -90.0, 0.0))
            collect(a, ticks)

        def shoots(*names: str) -> tuple:
            draws(_enchant_with(*names, item="bow") if names else "bow", 24)
            action(a, 6)
            collect(a, 2)
            (arrow,) = of_type(a, "kArrow").values()
            return said_one(a, "execute if items entity @s container.9 arrow")["with"][0], _entity_tag(a, "@e[type=arrow,limit=1]", "PierceLevel")
        assert [shoots(), shoots("ammo_use"), shoots("projectile_piercing")] == [(4, "0b"), (5, "0b"), (4, "2b")]

        def loaded() -> int:
            said = run_command(a, "data get entity @s SelectedItem.components.minecraft:charged_projectiles")["said"][0]
            return shown(said["with"][-1]).count("minecraft:arrow") if said.get("translate", "").endswith("query") else 0
        for names, least, most in ((("projectile_count",), 0, 2), (("projectile_count", "projectile_spread"), 26, 32)):       # (twenty degrees to each side, in 256ths)
            draws(_enchant_with(*names, item="crossbow"), 30)
            action(a, 6)
            collect(a, 2)
            assert loaded() == 3, names
            a.send("use_item", varint(0) + varint(2) + struct.pack(">ff", -90.0, 0.0))
            collect(a, 2)
            turned = [e.faced[0] for e in of_type(a, "kArrow").values()]
            assert len(turned) == 3 and least <= max(turned) - min(turned) <= most, (names, turned)
        draws("crossbow", 10)
        assert loaded() == 0
        draws(_enchant_with("time", item="crossbow"), 10)
        assert loaded() == 1
        for stack, rings in (("crossbow", False), (_enchant_with("sounds", item="crossbow"), True)):
            a.sounds.clear()
            draws(stack, 20)
            assert any(s[0] == mc.SOUND["kBlockBellUse"] for s in a.sounds) == rings, (stack, a.sounds)
        w.stop()


@test()
def enchant_each_hook_of_a_trident():
    """A trident that comes back; one that takes its holder along, in water; and what is heard of one that is thrown."""
    files = {"x/enchantment/back.json": _enchant_one("trident_return_acceleration", _enchant_add(3)),
             "x/enchantment/spin.json": _enchant({"trident_spin_attack_strength": _enchant_add(2)}), "x/enchantment/sound.json": _enchant({"trident_sound": ["block.bell.use"]})}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = (int(v) for v in SPAWN)

        def throws(*names: str) -> tuple:
            """Whether one flies, whether she has it, and whether a bell is heard."""
            run_command(a, "kill @e[type=trident]")
            _enchant_holds(a, _enchant_with(*names, item="trident") if names else "trident")
            a.sounds.clear(), a.entity_sounds.clear()
            a.send("use_item", varint(0) + varint(1) + struct.pack(">ff", -90.0, 0.0))
            collect(a, 14)
            action(a, 6)
            collect(a, 2)
            has = _enchant_so(a, "items entity @s weapon.mainhand trident")
            return bool(of_type(a, "kTrident")), has, any(s[0] == mc.SOUND["kBlockBellUse"] for s in a.entity_sounds + a.sounds)
        assert [throws(), throws("sound"), throws("back")] == [(True, False, False), (True, False, True), (True, False, False)]
        for _ in range(20):
            collect(a, 10)
            if not of_type(a, "kTrident"):
                break
        assert said_one(a, "execute if items entity @s container.* trident")["with"][0] == 1
        run_command(a, "clear @s")
        run_command(a, f"setblock {x} {y} {z} water")
        assert throws("spin") == (False, True, False)
        w.stop()


@test()
def enchant_each_hook_of_a_tool():
    """What an ore is worth to who mines it, how much a point mends, and what is done as a block begins to be broken."""
    here = {"type": "replace_block", "offset": [0, 1, 0], "block_state": {"type": "simple", "state": {"id": "gold_block"}}}
    files = {"x/enchantment/ore.json": _enchant_one("block_experience", _enchant_set(100)), "x/enchantment/mends.json": _enchant_one("repair_with_xp", {"type": "multiply", "factor": 5}),
             "x/enchantment/begins.json": _enchant_one("hit_block", here)}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = (int(v) for v in SPAWN)
        for names, least, most in (((), 0, 1), (("ore",), 7, 7)):       # (three to seven points: a level at the most; a hundred are seven)
            run_command(a, f"setblock {x + 1} {y} {z} diamond_ore")
            _enchant_holds(a, _enchant_with(*names, item="diamond_pickaxe") if names else "diamond_pickaxe")
            for what in (START_DESTROY, STOP_DESTROY):
                dig(a, (x + 1, y, z), 1, what, face=4)
                collect(a, 40)
            assert least <= said_one(a, "experience query @s levels")["with"][1] <= most, names
            run_command(a, "experience set @s 0 levels")
            run_command(a, "experience set @s 0 points")
        run_command(a, 'item replace entity @s weapon.mainhand with iron_sword[damage=100,enchantments={"x:mends":1}]')
        run_command(a, f"summon experience_orb {x}.5 {y} {z}.5 {{Value:7}}")
        collect(a, 12)
        assert _entity_tag(a, "@s", 'SelectedItem.components."minecraft:damage"') == "65"
        run_command(a, f"setblock {x + 1} {y} {z} stone")
        _enchant_holds(a, _enchant_with("begins"))
        dig(a, (x + 1, y, z), 3, START_DESTROY, face=4)
        collect(a, 2)
        assert _enchant_so(a, f"block {x + 1} {y + 1} {z} gold_block")
        w.stop()


@test()
def enchant_each_hook_of_a_rod():
    """A rod with such luck draws nothing but treasure; and one that takes half a minute off the wait is waited with for ever, for there is none
    left to begin with (FishingHook: another is drawn with every tick, and less than nothing is no wait)."""
    files = {"x/enchantment/luck.json": _enchant_one("fishing_luck_bonus", _enchant_add(300)), "x/enchantment/time.json": _enchant_one("fishing_time_reduction", _enchant_add(31))}
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", files)
        a, b, _, _, (bx, by, bz), press, hook, _ = _angler(w.start(gamemode="survival"))
        x, y, z = int(bx), int(by), int(bz)
        said_one(a, f"fill {x + 1} {y - 4} {z - 4} {x + 9} {y - 1} {z + 4} water")
        fish = {I[k] for k in ("kCod", "kSalmon", "kTropicalFish", "kPufferfish")}

        def bites(name: str) -> bool:
            run_command(a, "clear Bob")
            said_one(a, "give Bob " + _enchant_with(name, item="fishing_rod"))
            settle(a, b)
            press(pitch=40.0)
            return _until_by(a, lambda: hook().data.get(mc.HOOK_DATA["kBiting"], (0, False))[1], 760, 5)
        assert bites("luck")
        press()
        got = [e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()]
        assert got and not fish & set(got), got
        run_command(a, "kill @e[type=item]")
        assert not bites("time")
        w.stop()


@test()
def enchant_a_piece_wears_once_more_and_no_further():
    """Boots that wear where their wearer goes: put on, or worn by a step, they are another piece, which runs what they do once more - and that is
    the end of it (LivingEntity.collectEquipmentChanges). Those that break by it take back all that they gave."""
    files = {"x/enchantment/wears.json": _enchant({"location_changed": [{"effect": {"type": "change_item_damage", "amount": 1}}], "attributes": [{"id": "x:hard", "attribute": "armor", "amount": 3, "operation": "add_value"}]})}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = SPAWN
        run_command(a, f'summon husk {x + 5} {y} {z} {{NoAI:1b,Tags:["it"],equipment:{{feet:{{id:"iron_boots",components:{{enchantments:{{"x:wears":1}}}}}}}}}}')
        settle(a, ticks=10)
        worn = _entity_tag(a, "@e[tag=it,limit=1]", 'equipment.feet.components."minecraft:damage"')
        settle(a, ticks=60)
        assert _entity_tag(a, "@e[tag=it,limit=1]", 'equipment.feet.components."minecraft:damage"') == worn and int(worn) <= 2, worn

        def armor() -> float:
            return said_one(a, "attribute @s armor get")["with"][-1]
        _enchant_holds(a, 'iron_boots[damage=190,enchantments={"x:wears":1}]', "armor.feet")       # (they last for 195)
        assert armor() == 5.0
        for step in range(1, 6):
            a.send("move_player_pos", struct.pack(">dddB", x + step, y, z, 1))
            settle(a, ticks=4)
        assert armor() == 0.0 and not _enchant_so(a, "items entity @s armor.feet *")
        w.stop()


@test()
def enchant_soul_speed_wears_who_stands_still_once(srv: Server):
    """Without any pack: boots with soul speed wear one time in twenty-five that their wearer goes to another block, and once more as they are
    put on (LivingEntity.collectEquipmentChanges) - and a pair that wore by that is no other pair for it. Sixty-four husks who stand on
    soul sand are given boots sixty-four times, anew each time: hundreds wear by a point, and none by two (some six would, if that ran them again)."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    run_command(a, f"fill {x} {y - 1} {z} {x + 7} {y - 1} {z + 7} soul_sand")
    for i in range(64):
        run_command(a, f"summon husk {x + i % 8}.5 {y - 0.125} {z + i // 8}.5 {{{NO_SPEED},Silent:1b}}", ticks=1)       # (one without a mind has no ground under it)
    step_game(a, 3)
    once = 0
    for i in range(64):
        boots = ("iron_boots", "golden_boots")[i % 2]
        run_command(a, f"item replace entity @e[type=husk] armor.feet with {boots}[enchantments={{soul_speed:1}}]", ticks=1)
        step_game(a, 5)
        worn = [run_command(a, f"execute if items entity @e[type=husk] armor.feet {boots}[damage~{{damage:{{min:{n}}}}}]", ticks=1)["said"][0].get("with", [0])[0] for n in (1, 2)]
        once += worn[0]
        assert worn[1] == 0, (i, worn)
    assert 60 < once < 280, once            # (164 of 4096 on the average)


@test()
def enchant_thorns_answer_an_arrow(srv: Server):
    """Without any pack: whom an arrow hits asks its armor what it does to who has shot it (AbstractArrow.onHitEntity), as of a blade."""
    a = wet_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "tick unfreeze")
    run_command(a, f"tp @s {x} {y} {z}")
    _mob(a, "kHusk", f'summon husk {x + 4} {y} {z} {{Health:200f,equipment:{{chest:{{id:"iron_chestplate",components:{{enchantments:{{thorns:7}}}}}}}},'
         f'attributes:[{{id:"minecraft:max_health",base:200d}},{ENCHANT_STILL}]}}')
    _enchant_holds(a, "bow")
    run_command(a, "give @s arrow 9")
    a.send("move_player_rot", struct.pack(">ffB", -90.0, 5.0, 1))
    a.send("use_item", varint(0) + varint(1) + struct.pack(">ff", -90.0, 5.0))
    collect(a, 24)
    action(a, 6)
    collect(a, 24)
    mine = [e for e in a.damage_events if e[0] == a.entity_id]
    assert [e[1] for e in mine] == [mc.DAMAGE_TYPE["minecraft:thorns"]], a.damage_events


@test()
def enchant_a_piece_that_keeps_where_it_is():
    """`prevent_armor_change` and `prevent_equipment_drop` of an enchantment of a pack's are the curses': a helmet stays on the head it is on - a
    click takes it from nobody but a creative player -, and is gone where its wearer dies, where another falls."""
    files = {"x/enchantment/keeps.json": _enchant({"prevent_armor_change": {}, "prevent_equipment_drop": {}})}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        _enchant_holds(a, 'iron_helmet[enchantments={"x:keeps":1}]', "armor.head")
        _enchant_holds(a, "iron_boots", "armor.feet")
        for slot in (5, 8):
            for at in (slot, 20):
                menu_click(a, at, 0, PICKUP)
                settle(a)
        assert (_entity_tag(a, "@s", "equipment.head.id"), "iron_boots" in _entity_tag(a, "@s", "Inventory")) == ('"minecraft:iron_helmet"', True)
        run_command(a, "kill @s")
        come_back(a)
        settle(a, ticks=8)
        lies = [_enchant_so(a, f'entity @e[type=item,nbt={{Item:{{id:"minecraft:{what}"}}}}]') for what in ("iron_boots", "iron_helmet")]
        assert lies == [True, False], lies
        w.stop()


@test()
def enchant_a_ball_that_nobody_threw_is_nobodys_weapon():
    """ThrowableBallProjectile.onHitEntity: what is enchanted on a ball of ice is done to whom it hurts where somebody that lives has thrown it
    (doPostAttackEffectsWithItemSource: "source.getEntity() instanceof LivingEntity") - and not of one that nobody did, which hurts as much."""
    files = {"x/enchantment/burns.json": _enchant(_enchant_after({"type": "ignite", "duration": 9}))}
    with _PacksWorld() as w:
        a, _ = _enchant_world(w, files, gamemode="survival")
        x, y, z = SPAWN
        hers = ",Owner:[I;%d,%d,%d,%d],LeftOwner:1b" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))
        _enchant_pig(a)
        for whose, burns in (("", False), (hers, True)):
            had = _enchant_health(a)
            run_command(a, f'summon ice_ball {x + 3.5} {y + 0.5} {z} {{NoGravity:1b,Motion:[-1.5d,0d,0d]{whose},'
                           'Item:{id:"minecraft:ice_ball",count:1,components:{"minecraft:enchantments":{"x:burns":1}}}}')
            collect(a, 6)
            assert had - _enchant_health(a) >= 2.0, (whose, had)
            assert (int(_entity_tag(a, "@e[tag=it,limit=1]", "Fire").rstrip("s")) > 0) == burns, whose
            collect(a, 20)
