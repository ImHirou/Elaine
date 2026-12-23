# SPDX-License-Identifier: GPL-3.0-or-later
"""What mobs, their keepers and their traders say of who had to do with them: `compare.py records_probe -k keepers`.

Each step is an act, and what the statistics and the advancements of both players say behind it - all of them that count what was done, so
that what is counted too often is seen as well. How long they have been here and how far they went is left out: that is no act of theirs; nor is
what they picked up, which hangs on where the things fly that a mob leaves: two blocks from them it dies."""
import json
import struct
import time

import mcproto as mc

PARTS = {"keepers_bred", "keepers_tamed", "keepers_clicked", "keepers_thrown", "keepers_bucket", "keepers_traded", "keepers_cured",
         "keepers_fished", "keepers_raid"}

STILL = 'attributes:[{id:"minecraft:movement_speed",base:0d}],OnGround:1b'
TAME = mc._constants("entities.hpp", "tamable_animal")["kFlags"]
HORSE, HORSE_TAME = mc.HORSE_DATA["kIdFlags"], 2        # AbstractHorse.FLAG_TAME
OFFERS = "Offers:{Recipes:[{buy:{id:stick,count:1},sell:{id:bone,count:1},maxUses:3}]}"
QUICK_MOVE = 1


def _uuid(name: str) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


def record(p) -> dict:
    out: dict[str, list] = {}
    a, b = p.a, p.b
    begun = {id(c): {} for c in (a, b)}

    def of(client) -> dict:
        """What has been counted of it since it was asked last, and which advancements have come to have which criteria met."""
        counted = {k: v for k, v in client.ask_stats().items()
                   if not k.endswith(("_time", "_one_cm")) and not k.startswith("picked_up/") and "/minecraft:time_since_" not in k}
        met = {name: sorted(c for c, is_met in it["criteria"].items() if is_met) for name, it in client.advancements.items()}
        was, begun[id(client)] = begun[id(client)], met
        return {"counted": counted, "advancements": {name: got for name, got in met.items() if got and got != was.get(name)}}

    def step(part: str, name: str, **more) -> None:
        p.sync()
        out.setdefault(part, []).append((name, {"A": of(a), "B": of(b), **more}))

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def summon(kind: str, at: tuple, tag: str = "", up: float = 0.0):
        """A mob or a thing in the middle of the block at `at`, as A is shown it."""
        before = set(a.entities)
        x, y, z = p.at(*at)
        p.console(f"summon {kind} {x + 0.5} {y + up} {z + 0.5} {{{tag}}}")
        end = time.time() + 10.0
        while time.time() < end:
            p.sync()
            new = [e for i, e in a.entities.items() if i not in before and e.type == mc.ENTITY_TYPE["k" + "".join(w.capitalize() for w in kind.split("_"))]]
            if new:
                return new[0]
        raise AssertionError(f"no {kind} is shown")

    def hold(client, item: str | None, count: int = 1) -> None:
        """The first slot of its hotbar is this, and in its hand. (In creative mode: a survivor's is given on the console.)"""
        client.send("set_carried_item", struct.pack(">h", 0))
        client.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM[item] if item else 0, count if item else 0))
        p.sync()

    def given(client, item: str, count: int = 1) -> None:
        p.console(f"clear {client.name}")
        p.console(f"give {client.name} minecraft:{item} {count}")
        client.send("set_carried_item", struct.pack(">h", 0))
        p.sync()

    def click(client, e, hand: int = 0) -> None:
        client.send("interact", mc.interact(e.id, hand))
        p.sync()

    def gone() -> None:
        for _ in range(2):
            p.console("kill @e[type=!player]")
            p.run(21)

    step("keepers_bred", "before anything")
    p.console("time set 18000")

    if wants("keepers_bred"):
        for name, one, other in (("two cows that nobody fed", "", ""), ("...that B fed one of", f",LoveCause:{_uuid(b.name)}", "")):
            summon("cow", (0, 0, -1), f"{STILL},InLove:600{one}")
            summon("cow", (0, 0, 0), f"{STILL},InLove:600{other}")
            p.run(80)
            step("keepers_bred", name)
            gone()
        cows = [summon("cow", (0, 0, z), STILL) for z in (-1, 0)]
        hold(a, "kWheat")
        for cow in cows:
            click(a, cow)
        p.run(80)
        step("keepers_bred", "two that A feeds")
        gone()
        for kind in ("turtle", "fox"):
            for z in (-1, 0):
                summon(kind, (0, 0, z), f"{STILL},InLove:600,LoveCause:{_uuid(a.name)}")
            p.run(80)
            step("keepers_bred", f"two of a {kind} that A fed")
            gone()
        hold(a, None)

    if wants("keepers_tamed"):
        wolf = summon("wolf", (0, 0, 0), f'{STILL},variant:"minecraft:ashen"')
        hold(a, "kBone")
        for _ in range(60):
            click(a, wolf)
            p.run(1)
            if wolf.data.get(TAME, (0, 0))[1] & 4:
                break
        step("keepers_tamed", "a wolf that took to A", is_tame=bool(wolf.data.get(TAME, (0, 0))[1] & 4))
        gone()
        # A horse of the best temper takes to who sits on it, once it thinks of it: when, is drawn.
        horse = summon("horse", (0, 0, 0), f"{STILL},Temper:100")
        hold(b, None)
        click(b, horse)
        step("keepers_tamed", "B sits on a horse")
        is_tame = lambda: bool(horse.data.get(HORSE, (0, 0))[1] & HORSE_TAME)       # noqa: E731
        for _ in range(100):
            if is_tame():
                break
            p.run(10)
        step("keepers_tamed", "a horse that took to B", is_tame=is_tame())
        gone()
        x, y, z = p.at(-2, 0, 0)
        p.console(f"tp {b.name} {x}.5 {y} {z}.5")

    if wants("keepers_clicked"):
        armadillo = summon("armadillo", (0, 0, 0), STILL)
        p.run(3)
        for item in ("kStick", "kBrush"):
            hold(a, item)
            click(a, armadillo)
            step("keepers_clicked", f"an armadillo and a {item}")
        gone()
        hers = f'{STILL},Owner:{_uuid(a.name)},Sitting:1b,equipment:{{body:{{id:"minecraft:wolf_armor",count:1%s}}}}'
        for name, worn in (("whole", ""), ("damaged", ',components:{"minecraft:damage":8}')):
            wolf = summon("wolf", (0, 0, 0), hers % worn)
            p.run(2)
            hold(a, "kArmadilloScute")
            click(a, wolf)
            step("keepers_clicked", f"a scute on a wolf's {name} armor")
            for client in (b, a):
                hold(client, "kShears")
                click(client, wolf)
                step("keepers_clicked", f"shears on a wolf's {name} armor, in the hand of {'A' if client is a else 'B'}")
            gone()
        # A lead that goes on, and one in the hand of who takes the other off.
        frog = summon("frog", (0, 0, 0), f'{STILL},variant:"minecraft:warm"')
        hold(a, "kLead")
        click(a, frog)
        step("keepers_clicked", "a frog on a lead")
        frog = summon("frog", (0, 0, 1), f'{STILL},variant:"minecraft:cold",leash:{{UUID:{_uuid(a.name)}}}')
        p.run(2)
        click(a, frog)
        step("keepers_clicked", "a frog that is let go of with a lead in the hand")
        gone()
        hold(b, None)

        # What lights a sulfur cube.
        for mode, item, count in (("creative", "fire_charge", 1), ("survival", "fire_charge", 2), ("survival", "fire_charge", 1),
                                  ("survival", "flint_and_steel", 1)):
            p.console(f"gamemode {mode} {b.name}")
            cube = summon("sulfur_cube", (0, 0, 0), 'NoAI:1b,Size:1,equipment:{body:{id:"minecraft:tnt",count:1}}')
            p.run(3)
            given(b, item, count)
            click(b, cube)
            step("keepers_clicked", f"{count} {item} in {mode} mode, and a sulfur cube with TNT")
            gone()
        p.console(f"clear {b.name}")
        p.console(f"gamemode creative {b.name}")

    if wants("keepers_thrown"):
        for name, thrower in (("nobody", None), ("B", b)):
            thrown = f",Thrower:{_uuid(thrower.name)}" if thrower else ""
            piglin = summon("piglin", (4, 0, 0), f"{STILL},IsImmuneToZombification:1b")
            p.run(2)
            summon("item", (4, 0, 0), f'Item:{{id:"minecraft:gold_ingot",count:1}}{thrown}')
            p.run(5)
            step("keepers_thrown", f"gold that {name} threw, and a piglin", has=(piglin.equipment.get(1) or (0,))[0] == mc.ITEM["kGoldIngot"])
            gone()
        # What an allay brings to a note block that it heard, for B whom it likes.
        p.console(f"setblock {p.w(8, 0, 0)} note_block")
        cake = '{id:"minecraft:cake",count:1}'
        summon("allay", (10, 1, 0), 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}],'
                                    f"equipment:{{mainhand:{cake}}},Inventory:[{cake}],"
                                    f'Brain:{{memories:{{"minecraft:liked_player":{{value:{_uuid(b.name)}}}}}}}')
        p.run(2)
        step("keepers_thrown", "an allay that has a cake for B")
        p.console(f"setblock {p.w(8, -1, 0)} redstone_block")
        lies = lambda: any(e.type == mc.ENTITY_TYPE["kItem"] for e in a.entities.values())      # noqa: E731
        for _ in range(100):
            if lies():
                break
            p.run(1)
        step("keepers_thrown", "...and brings it to a note block", lies_there=lies())
        gone()
        p.console(f"setblock {p.w(8, 0, 0)} air")
        p.console(f"setblock {p.w(8, -1, 0)} grass_block")

    if wants("keepers_bucket"):
        for mode in ("creative", "survival"):
            p.console(f"gamemode {mode} {b.name}")
            cod = summon("cod", (0, 0, 0), "NoAI:1b")
            given(b, "water_bucket")
            click(b, cod)
            p.run(1)
            step("keepers_bucket", f"a cod and a bucket in {mode} mode", there=cod.id in a.entities)
            gone()
        p.console(f"clear {b.name}")
        p.console(f"gamemode creative {b.name}")

    if wants("keepers_traded"):
        for kind, more in (("villager", ',VillagerData:{type:"minecraft:plains",profession:"minecraft:nitwit",level:1}'), ("villager", f",{OFFERS}"),
                           ("wandering_trader", f",{OFFERS}")):
            seller = summon(kind, (0, 0, 0), f"NoAI:1b{more}")
            p.run(2)
            name = f"a {kind}{'' if OFFERS in more else ' with nothing to sell'}"
            p.console(f"clear {a.name}")
            hold(a, None)
            for hand in (1, 0):
                a.window = None
                click(a, seller, hand)
                step("keepers_traded", f"{name}, by the {'other' if hand else 'main'} hand", opens=bool(a.window))
                if a.window and hand:
                    a.send("container_close", mc.varint(a.window["id"]))
                    p.sync()
            if a.window:
                p.console(f"give {a.name} minecraft:stick 2")
                a.send("select_trade", mc.varint(0))
                # (All of it at once: as often as there is a payment.)
                a.send("container_click", mc.varint(a.window["id"]) + mc.varint(12345) + struct.pack(">hb", 2, 0) + mc.varint(QUICK_MOVE) + mc.varint(0) +
                       mc.hashed_stack(None))
                step("keepers_traded", f"{name}, and two sticks sold to it")
                a.send("container_close", mc.varint(a.window["id"]))
                p.sync()
            gone()

    if wants("keepers_cured"):
        for name, tag in (("nobody", ""), ("B", f",ConversionPlayer:{_uuid(b.name)}")):
            summon("zombie_villager", (0, 0, 0), f"NoAI:1b,ConversionTime:2{tag}")
            p.run(4)
            step("keepers_cured", f"a zombie villager that {name} fed",
                 villagers=sum(e.type == mc.ENTITY_TYPE["kVillager"] for e in a.entities.values()))
            gone()

    if wants("keepers_fished"):
        # (A stands aside: a hook is in whoever it meets first.)
        x, y, z = p.at(-2, 0, 6)
        p.console(f"tp {a.name} {x}.5 {y} {z}.5")
        p.console(f"gamemode survival {b.name}")
        given(b, "fishing_rod")
        for seq, item in enumerate(("stone", "cod")):
            summon("item", (-1, 0, 0), f'Item:{{id:"minecraft:{item}",count:1}},PickupDelay:32767s,NoGravity:1b', up=1.495)
            for turn in range(2):
                b.send("use_item", mc.varint(0) + mc.varint(100 + 2 * seq + turn) + struct.pack(">ff", -90.0, 0.0))
                p.sync()
                p.run(3)
            step("keepers_fished", f"a hook that was in a {item}")
            gone()
        p.console(f"clear {b.name}")
        p.console(f"gamemode creative {b.name}")

    if wants("keepers_raid"):
        # A village is a bed that a villager has taken. (An omen is over in a game that stands, too: a player's effects are its own. And no
        # wave comes: that would be three hundred ticks of the game from here.)
        OMEN = mc.EFFECT["kRaidOmen"]

        def omen() -> None:
            """B's omen of a raid, a second long, is over."""
            p.console(f"effect give {b.name} minecraft:raid_omen 1 0")
            for _ in range(80):
                p.sync()
                if OMEN not in b.effects.get(b.entity_id, {}):
                    break

        def brings() -> None:
            """A bad omen, where a village is, becomes one of a raid - half a minute long, which is a second here: whence it is stays."""
            p.console(f"effect give {b.name} minecraft:bad_omen 1000 0")
            for _ in range(6):
                p.sync()
            p.console(f"effect clear {b.name}")
            omen()

        p.console("difficulty easy")
        p.console("time set 1000")
        omen()
        step("keepers_raid", "an omen that came of no village")
        p.console(f"setblock {p.w(4, 0, 0)} red_bed[facing=north,part=head]")
        p.console(f"setblock {p.w(4, 0, 1)} red_bed[facing=north,part=foot]")
        summon("villager", (4, 0, 3), "Invulnerable:1b")
        has_home = lambda: "commands.data.entity.query" in json.dumps(      # noqa: E731
            p.said(a, 'data get entity @e[type=villager,limit=1,sort=nearest] Brain.memories."minecraft:home"'))
        for _ in range(40):
            if has_home():
                break
            p.run(10)
        step("keepers_raid", "a villager with a bed", has=has_home())
        for name in ("a raid that B brings", "...and adds to, before any of it has come"):
            brings()
            step("keepers_raid", name)
        p.console("difficulty peaceful")        # (which ends it)
        p.run(2)
        for z in (0, 1):
            p.console(f"setblock {p.w(4, 0, z)} air")
        gone()
    p.console("time set 6000")
    return out
