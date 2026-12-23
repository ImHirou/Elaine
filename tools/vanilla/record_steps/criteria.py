# SPDX-License-Identifier: GPL-3.0-or-later
"""What the triggers of advancements ask (docs/conventions/records.md, "Triggers"): `compare.py records_probe -k asks`.

Somebody who is new to the server is given things, is put into places, looks at things; and each step is what its client has been told
since the last: which criteria of which advancements are met, and what is made by the recipes it was given - these **in the order they
came**, for one stack is asked for by many criteria, and vanilla awards them in the order of a hash map of a newcomer's."""
import math
import struct

import mcproto as mc

PARTS = {"asks_stacks", "asks_menus", "asks_places", "asks_things"}

NAMES = {number: name for name, number in mc.ITEM.items()}
DROP_ONE, RELEASE = 5, 6                                # ServerboundPlayerActionPacket.Action
A_SECOND = 22                                           # loops: every twentieth of a player's ticks asks where it is


def made(entry: dict) -> str:
    """What a recipe makes, by name: an item, or a stack of it - or what kind of thing else shows it."""
    result = entry["recipe"]["result"]
    item = result.get("item")
    return result["type"] if item is None else NAMES[item[0] if isinstance(item, tuple) else item]


class Newcomer:
    """Somebody who joins now, stands where the module's place is, and says what is new to it."""

    def __init__(self, p, label: str):
        self.p, self.label, self.seq = p, label, 9000
        self.met: dict = {}
        self.come()

    @property
    def name(self) -> str:
        return self.c.name

    def come(self) -> None:
        self.c = self.p.third(self.label)
        self.packets, self.level = 0, "overworld"
        self.do("gamemode creative @")

    def go(self) -> None:
        self.p.gone(self.c)

    def do(self, line: str) -> None:
        """A command of the console's, of which `@` is this player."""
        self.p.console(line.replace("@", self.name))

    def to(self, dx: float, dy: float, dz: float, level: str = "overworld") -> None:
        """It is put into the middle of that block's column, `dy` over the grass, in this dimension or another."""
        x, y, z = self.p.at(math.floor(dx), 0, math.floor(dz))
        before = len(self.c.respawns)
        self.do(f"execute in minecraft:{level} run tp @ {x + 0.5} {y + dy} {z + 0.5} 0 0")
        self.p.sync()
        self.arrives(before, level != self.level)
        self.level = level

    def arrives(self, before: int, anew: bool = True) -> None:
        """The chunks about it are there; of a level that is made anew (`respawn`), which may be some loops later, its client says so."""
        for _ in range(100):
            if not anew or len(self.c.respawns) > before:
                break
            self.p.sync()
        self.p.sync()
        self.p.lock.chunks(self.c)
        if anew:
            self.c.send("player_loaded")
            self.p.sync()

    def stand(self, dx: float, dy: float, dz: float, ground: bool = True) -> None:
        """...and its client says so itself: on the ground, or not."""
        self.to(dx, dy, dz)
        self.c.send("move_player_pos", struct.pack(">dddB", *self.c.pos, ground))
        self.p.sync()

    def fly(self, flies: bool) -> None:
        """(Whom nothing holds up falls by the server's own reckoning in each of its ticks, and is put back: where it is is asked in
        between. Who flies stays.)"""
        self.c.send("player_abilities", b"\x02" if flies else b"\x00")
        self.p.sync()

    def look(self, yaw: float, pitch: float) -> None:
        self.c.send("move_player_rot", struct.pack(">ffB", yaw, pitch, 1))
        self.c.rot = (yaw, pitch)

    def hold(self, item: str | None, count: int = 1) -> None:
        self.c.send("set_carried_item", struct.pack(">h", 0))
        self.c.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM[item] if item else 0, count if item else 0))
        self.p.sync()

    def hotbar(self, slot: int) -> None:
        self.c.send("set_carried_item", struct.pack(">h", slot))

    def point(self, pos: tuple) -> None:
        """The right button on the top of a block."""
        self.seq += 1
        self.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*pos) + mc.varint(1) + struct.pack(">fff", 0.5, 1.0, 0.5) +
                    b"\x00\x00" + mc.varint(self.seq))
        self.p.sync()

    def use(self, yaw: float, pitch: float) -> None:
        self.seq += 1
        self.c.rot = (yaw, pitch)
        self.c.send("use_item", mc.varint(0) + mc.varint(self.seq) + struct.pack(">ff", yaw, pitch))

    def action(self, kind: int) -> None:
        self.c.send("player_action", mc.varint(kind) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))

    def shut(self) -> None:
        if self.c.window:
            self.c.send("container_close", mc.varint(self.c.window["id"]))
            self.c.window = self.c.cursor = None
        self.p.sync()

    def forget(self, *names: str) -> None:
        for name in names or ("everything",):
            self.do(f"advancement revoke @ {'only minecraft:' + name if name != 'everything' else name}")
        self.news()

    def news(self, loops: int = 3) -> dict:
        for _ in range(loops):
            self.p.lock.mark()
        c = self.c
        met = {name: sorted(k for k, is_met in it["criteria"].items() if is_met) for name, it in c.advancements.items()}
        was, self.met = self.met, met
        came = [made(entry) for packet in c.book_packets[self.packets:] for entry in packet["added"].values()]
        self.packets = len(c.book_packets)
        return {"met": {name: got for name, got in met.items() if got and got != was.get(name)}, "recipes": came}

    def met_of(self, name: str, loops: int) -> dict:
        """What is met of this one, new or not, when so many loops are over. (For what is asked once in twenty of them: in which it was
        is nobody's to say.)"""
        self.news(loops)
        return {"met": self.met.get("minecraft:" + name)}


def asks_stacks(p, out: list) -> None:
    n = Newcomer(p, "stacks")
    out.append(("somebody new", n.news()))
    n.to(-2, 0, 0)
    for what in ("cobblestone", "stick", "cobblestone 5", "oak_planks", "white_wool", "iron_ingot", "redstone", "copper_ingot", "dirt", "netherite_ingot"):
        n.do(f"item replace entity @ hotbar.0 with minecraft:{what}")
        out.append((f"{what} in its hotbar", n.news()))
    n.do("clear @")
    n.news()
    for i in range(1, 11):
        n.do(f"item replace entity @ inventory.{2 * i} with minecraft:dirt {i}")
        if i >= 9:
            out.append((f"dirt in {i} slots", n.news()))
    n.do("clear @")
    n.news()
    for slot, what in (("inventory.0", "verdant_froglight 4"), ("weapon.offhand", "ochre_froglight"), ("inventory.0", "pearlescent_froglight"),
                       ("hotbar.4", "verdant_froglight"), ("armor.head", "netherite_helmet"), ("hotbar.1", "netherite_leggings"),
                       ("inventory.7", "netherite_boots"), ("armor.chest", "netherite_chestplate")):
        n.do(f"item replace entity @ {slot} with minecraft:{what}")
        out.append((f"{what} at {slot}", n.news()))
    n.do("clear @")
    x, y, z = p.at(-2, 0, 0)
    n.do(f'summon item {x + 0.5} {y} {z + 0.5} {{Item:{{id:"minecraft:diamond",count:2}},PickupDelay:0s}}')
    p.run(2)
    out.append(("diamonds that it picks up", n.news()))
    n.go()


def asks_menus(p, out: list) -> None:
    n = Newcomer(p, "menus")
    n.to(-2, 0, 0)
    chest = p.at(0, 0, 0)
    n.do(f"setblock {p.w(0, 0, 0)} chest")
    for slot, what in enumerate(("cobblestone 3", "stick", "diamond", "obsidian", "iron_ingot", "oak_log", "lava_bucket")):
        n.do(f"item replace entity @ container.{slot * 4} with minecraft:{what}")
    n.news()

    def forgets() -> None:
        n.do("recipe take @ *")
        n.forget()
        n.do("recipe take @ *")
        n.news()
    forgets()
    out.append(("it has made nothing, and what it has stays where it is", n.news(8)))
    n.hotbar(7)
    n.point(chest)
    out.append(("it opens a chest", n.news()))
    forgets()
    n.do("item replace entity @ armor.head with minecraft:carved_pumpkin")
    out.append(("a pumpkin on its head, which no chest shows", n.news(8)))
    n.shut()
    out.append(("...and shuts it", n.news()))
    n.hotbar(0)
    n.action(DROP_ONE)
    out.append(("one of three is thrown away", n.news()))
    forgets()
    n.do(f'setblock {p.w(0, 0, 0)} lectern[has_book=true]{{Book:{{id:"minecraft:writable_book",count:1}}}}')
    n.hotbar(7)
    n.point(chest)
    out.append(("it opens a lectern", n.news()))
    n.shut()
    out.append(("...and shuts that", n.news()))
    n.to(-2, 130, 0, "the_end")
    out.append(("it goes to the end", n.news(8)))
    n.to(-2, 0, 0)
    out.append(("...and comes back", n.news(8)))
    forgets()
    n.do("gamemode spectator @")                        # (who keeps what it has, whatever the rules say)
    n.do("kill @")
    n.news(30)
    n.do("recipe take @ minecraft:crafting_table")
    n.do("advancement revoke @ only minecraft:recipes/decorations/crafting_table")
    n.do("item replace entity @ hotbar.5 with minecraft:redstone")
    out.append(("its death is over, and it is out of the level", n.news(8)))
    before = len(n.c.respawns)
    n.c.send("client_command", mc.varint(0))            # PERFORM_RESPAWN
    n.arrives(before)
    out.append(("it comes back from death with what it had", n.news(8)))
    n.do("gamemode creative @")
    forgets()
    n.go()
    n.come()
    n.met = {}
    out.append(("it leaves, and joins again", n.news()))
    n.do(f"setblock {p.w(0, 0, 0)} air")
    n.do("clear @")
    n.go()
    p.console("kill @e[type=item]")
    p.run(1)


def asks_places(p, out: list) -> None:
    n = Newcomer(p, "places")
    n.to(-2, 0, 0)
    n.do("advancement grant @ only minecraft:adventure/root")          # (so that its client is shown the next)
    time_, plains = "adventure/adventuring_time", "minecraft:adventure/adventuring_time minecraft:plains"
    out.append(("it is in the plains", n.met_of(time_, A_SECOND)))
    n.fly(True)
    # (The highest block that can be built in is at 319, and the grass is at -61.)
    for name, dy in (("far over everything", 500), ("a block over what can be built in", 380), ("in the highest block there is", 379.5)):
        n.to(-2, dy, 0)
        n.do(f"advancement revoke @ only {plains}")
        out.append((name, n.met_of(time_, 2 * A_SECOND)))
    n.to(-2, 380, 0)
    n.do(f"advancement revoke @ only {plains}")
    n.fly(False)
    out.append(("it falls from a block over what can be built in", n.met_of(time_, 2 * A_SECOND)))
    n.to(-2, 0, 0)

    light = "adventure/walk_on_powder_snow_with_leather_boots"
    n.do(f"setblock {p.w(0, 0, 0)} powder_snow")
    n.do("item replace entity @ armor.feet with minecraft:leather_boots")
    n.stand(-2, 0, 0)
    out.append(("leather boots on grass", n.met_of(light, 2 * A_SECOND)))
    n.fly(True)
    n.stand(0, 1, 0, ground=False)
    out.append(("leather boots right over powder snow, in flight", n.met_of(light, 2 * A_SECOND)))
    n.do("item replace entity @ armor.feet with minecraft:iron_boots")
    n.fly(False)
    n.stand(0, 1, 0)
    out.append(("iron boots on powder snow", n.met_of(light, 2 * A_SECOND)))
    n.do("item replace entity @ armor.feet with minecraft:leather_boots")
    n.stand(0, 1, 0)
    out.append(("leather boots on powder snow", n.met_of(light, 2 * A_SECOND)))
    n.to(-2, 0, 0)
    n.do(f"setblock {p.w(0, 0, 0)} air")
    n.do("clear @")
    n.go()


def asks_things(p, out: list) -> None:
    n = Newcomer(p, "things")
    n.to(-2, 0, 0)
    n.news()
    # A parrot twelve blocks south, seen through a spyglass.
    x, y, z = p.at(-2, 0, 0)
    n.do(f"summon parrot {x + 0.5} {y} {z + 12.5} {{NoAI:1b,NoGravity:1b,Silent:1b}}")
    n.do(f'summon cow {x + 0.5} {y} {z + 6.5} {{NoAI:1b,Silent:1b,Tags:["before"]}}')
    n.do(f"setblock {p.w(-2, 0, 9)} stone")
    p.run(1)
    n.hold("kSpyglass")
    n.use(90.0, 5.0)
    out.append(("a spyglass that looks west", n.news(5)))
    n.look(0.0, 5.0)
    out.append(("...south, where a cow is, a wall and a parrot", n.news(5)))
    n.do(f"setblock {p.w(-2, 0, 9)} air")
    out.append(("...a cow and a parrot", n.news(5)))
    n.do(f"setblock {p.w(-2, 0, 9)} stone")
    p.console(f"tp @e[tag=before] {x + 10.5} {y} {z - 6.5}")
    out.append(("...a wall and a parrot", n.news(5)))
    n.do(f"setblock {p.w(-2, 0, 9)} air")
    out.append(("...and a parrot", n.news(5)))
    n.action(RELEASE)
    n.hold(None)
    p.console("kill @e[type=!player]")
    p.run(25)

    # A comparator, placed by who looks this way, on each side of a chiseled bookshelf.
    shelf = (1, 0, 0)
    n.do(f"setblock {p.w(*shelf)} chiseled_bookshelf")
    for side, dx, dz in (("north", 0, -1), ("west", -1, 0), ("south", 0, 1), ("east", 1, 0)):
        for way, yaw in (("south", 0.0), ("west", 90.0), ("north", 180.0), ("east", -90.0)):
            n.hold("kComparator")
            n.look(yaw, 45.0)
            p.sync()
            n.point(p.at(shelf[0] + dx, -1, shelf[2] + dz))
            got = n.news()
            out.append((f"a comparator {side} of a bookshelf, by who looks {way}", {"met": got["met"]}))
            n.do(f"setblock {p.w(shelf[0] + dx, 0, shelf[2] + dz)} air")
            n.forget("adventure/read_power_of_chiseled_bookshelf")
    n.do(f"setblock {p.w(*shelf)} air")
    n.hold(None)
    p.console("kill @e[type=!player]")
    p.run(1)
    n.go()


def record(p) -> dict:
    p.console("gamerule minecraft:show_advancement_messages false")
    # (The two that are there all the time stand aside: what lies at a newcomer's feet is its own to pick up, and nobody is in its way.)
    for c in (p.a, p.b):
        p.console(f"tp {c.name} {p.w(-2, 0, -14)}")
    p.sync()
    for c in (p.a, p.b):
        p.lock.chunks(c)
    out: dict[str, list] = {}
    for part in (asks_stacks, asks_menus, asks_places, asks_things):
        if not p.only or part.__name__ in p.only:
            part(p, out.setdefault(part.__name__, p.steps(part.__name__)))
    p.console("gamerule minecraft:show_advancement_messages true")
    return out
