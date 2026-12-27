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
    settle(a, ticks=24)         # (an arm that holds something else has to rest)


def _enchant_hits(a: Client, target: int) -> None:
    a.send_together(("attack", varint(target)), ("punch",))
    settle(a, ticks=4)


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
        run_command(a, "damage @e[tag=it,limit=1] 5 x:mine")
        settle(a, ticks=24)
        assert a.damage_events[-1][1] == len(mc.DAMAGE_TYPE), a.damage_events[-1]
        w.stop()


@test()
def enchant_one_of_the_jars_is_what_a_pack_makes_of_it():
    """A pack's `sharpness` is another: a sword with it hits as one without, and is on fire with every hit. The jar's `smite`, which nobody has
    touched, adds what it always did - though the hook asks the files now. A filter takes `knockback` away: no stack has it any more."""
    files = {"minecraft/enchantment/sharpness.json": _enchant(_enchant_after({"type": "ignite", "duration": 5}))}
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
        run_command(a, "give @s arrow 9")
        _enchant_holds(a, 'bow[enchantments={"x:gilds":1}]')

        def shoot(pitch: float = 0.0) -> None:
            a.send("move_player_rot", struct.pack(">ffB", -90.0, pitch, 1))
            a.send("use_item", varint(0) + varint(1) + struct.pack(">ff", -90.0, pitch))
            collect(a, 24)
            action(a, 6)        # (RELEASE_USE_ITEM)
            collect(a, 24)
        shoot()
        assert run_command(a, f"execute if block {x + 5} {y + 1} {z} gold_block")["said"][0]["translate"] == "commands.execute.conditional.pass"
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
    push = {"type": "apply_impulse", "direction": [1e300, 1e300, 1e9], "coordinate_scale": [1, 1, 1], "magnitude": 1e30}
    none = {"type": "exponent", "base": -1, "power": 0.5}
    ticks = {"blasts": [blast] * 1000, "disks": [disk] * 50, "throws": [push, {"type": "summon_entity", "entity": "armor_stand"}] * 20, "calls": [{"type": "run_function", "function": "x:calls"}] * 200}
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
        assert 1000 <= _packs_score(a, "n") and _packs_score(a, "n") % 1000 == 0, "a function is cut where max_command_sequence_length says"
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
        run_command(a, "item replace entity Bob armor.feet with " + _enchant_with("keeps", protection=4))
        assert abs(lost() - 8.4) < 1e-4, "sixteen of a hundred less"
        run_command(a, "item replace entity Bob armor.feet with " + _enchant_with("keeps", "heavy", protection=4))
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
        run_command(a, "item replace entity @s armor.chest with " + _enchant_with("safe"))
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


@test()
def enchant_thorns_answer_an_arrow(srv: Server):
    """Without any pack: whom an arrow hits asks its armor what it does to who has shot it (AbstractArrow.onHitEntity), as of a blade."""
    a = wet_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "tick unfreeze")
    run_command(a, f"tp @s {x} {y} {z}")
    run_command(a, "give @s arrow 9")
    _mob(a, "kHusk", f'summon husk {x + 4} {y} {z} {{Health:200f,equipment:{{chest:{{id:"iron_chestplate",components:{{enchantments:{{thorns:7}}}}}}}},'
         f'attributes:[{{id:"minecraft:max_health",base:200d}},{ENCHANT_STILL}]}}')
    _enchant_holds(a, "bow")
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
        lies = [said_one(a, f'execute if entity @e[type=item,nbt={{Item:{{id:"minecraft:{what}"}}}}]')["translate"].rsplit(".", 1)[1] for what in ("iron_boots", "iron_helmet")]
        assert lies == ["pass_count", "fail"], lies
        w.stop()
