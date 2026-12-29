#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""When does a server show a player's arm swinging? Record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py swing_probe                # both servers, both recordings, the diff
    swing_probe.py record <port> <out.json> <nameA> <nameB> <console>
    swing_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode, creative): A watches, B does
what a client's left and right mouse buttons do - punches the air, punches again before and after
the first swing is half over, hits A, places blocks with either hand, clicks where nothing can be
placed, breaks the blocks again, drops items around a punch, punches and stabs with a spear,
empties buckets of water and lava beside itself and fills them again - and, as a survivor, mines:
holds the button down on a block until the server has counted so many ticks, lets go too early,
changes its mind, with a tool, with the wrong one, with one that is nearly worn out - and eats
(`--only=eat`): an apple, sweet berries on stone (the sprint key held), a stew, honey, milk, chorus
fruit, a slice of cake, with either hand, and every way of stopping half way.
Every packet either of them receives about B's arm, about a block or as a sound is logged per
step with its bytes. `diff` lines two recordings up step by step.

A swing is the client's own prediction (Minecraft.startAttack / continueAttack, dropItem): the
server only passes it on to the others, and decides whether it counts as a new swing at all
(LivingEntity.SwingState.startIfAble). That decision depends on the ticks between two packets, so
the steps keep clear of its edges: two packets are sent in one write, two ticks apart or five.

The reference is the vanilla server, run under the rules in AGENTS.md (see entity_probe.py for the properties it needs; gamemode=creative and spawn-protection=0 matter here).
tools/vanilla/compare.py starts it and ours and hands `record` the console of each: the probe
keeps a server in step by it (pace.py), so a recording is the same script at the same ticks on
either server, and waits for no clock.

Reading the diff:
  * Use names vanilla has not seen. The blocks B places it breaks again and what it drops it
    picks up again, so the world is left as it was found.
  * Sounds are compared by event, source, volume and pitch; block updates by state; positions,
    entity ids and seeds differ by nature and are cut.
  * A vanilla flat world has animals in it: what happens to blocks further than four blocks
    from B (a sheep eating grass) and the sounds of anything but players and blocks are left out.
  * Mining (`--only=mine` records that part alone): a tick of it is a level event of the miner's
    own (2019 / 2020), which is how the script counts - B lets go when it has seen so many, and
    what it sends is read one to three ticks later. So the runs of those events are shown as one
    row, and every case ends in the middle of a stage of the cracks. A block that is let go of
    too early is counted on by the server's loops, and such a case lasts until it has gone, every
    stage of its cracks told. Beside a build or a test run a bot is late by
    more than that now and then, and a step ends a stage further on: run it again.
  * Eating: how loud and how high a bite sounds is each server's own draw, and so is where a
    chorus fruit takes its eater - the rows say which sound, that it went, and what of the teleport is an
    offset to its client. A vanilla server swings the arm twice for a slice of cake (one row).
  * A swing that is begun again in the tick it began in, the same to whoever sees it, is one row
    however often it is told: a vanilla server says it each time, ours once.
  * Hits (`--only=hit`): what a blow sounds like, whom it hurts by how much, how far it throws, what it
    shows. The pig that takes them has its wits on a vanilla server and none on ours: what it does by
    itself while the game runs (a grunt, a hop) is left out, and a hop in the very tick of a hit would
    show as a difference - run it again. What the tracker tells in a step is compared as a set; of an
    entity it merely sees a client is told fewer attributes by ours (docs/architecture.md, "Attributes").
  * What else is used in a hand has a section each (`--only=book`, `horn`, `spyglass`, `compass`, `stick`, `map`): books that are written,
    signed and opened, a goat's horn, a spyglass, a compass on a lodestone, the debug stick, a map on a banner.
  * Known differences that remain are listed in docs/architecture.md ("Items", "Compared with
    vanilla"): the spear.
"""
from __future__ import annotations

import bisect
import json
import math
import struct
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from inventory_probe import Actor  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from mcproto import varint  # noqa: E402

ARM = {"swing_animation", "entity_event", "animate", "hurt_animation", "damage_event", "set_equipment"}
WORLD = {"block_update", "section_blocks_update", "level_event", "block_destruction", "sound", "sound_entity"}
ITEMS = {"add_entity", "remove_entities", "take_item_entity"}
# What a hit brings besides (the section `hit`, and compared of its steps alone).
OF_HITS = {"set_health", "set_entity_motion", "level_particles", "update_attributes", "explode", "add_entity_motion"}
# What the last sections bring besides (USED, and compared of their steps alone): a book that opens, what is said over the hotbar.
OF_USED = {"open_book", "system_chat", "map_item_data"}
USED = {"book", "horn", "spyglass", "compass", "stick", "map"}
LOGGED = ARM | WORLD | ITEMS | OF_HITS | OF_USED | {"container_set_content", "container_set_slot", "disconnect", "set_action_bar_text",
                                          "block_changed_ack", "set_entity_data", "cooldown", "update_mob_effect",
                                          "remove_mob_effect", "player_position"}

# ServerboundPlayerActionPacket.Action
START_DESTROY, ABORT_DESTROY, STOP_DESTROY, DROP_ONE, RELEASE_USE, SWAP_HANDS, STAB = 0, 2, 3, 5, 6, 8, 9
DOWN, UP = 0, 1
MINING_EVENTS = (2019, 2020)   # LevelEvent.PARTICLES_DESTROY_PROGRESS, PARTICLES_AND_SOUND_DESTROY_PROGRESS
# What is compared of the steps of mining alone: the ack of a prediction, a slot that is told again (a tool
# that wore), the stack an item on the ground is. (In the steps before them a vanilla server tells a slot by
# sending the whole menu where ours sends the slot - a bucket that was emptied - which this probe does not look at.)
OF_MINING = {"block_changed_ack", "container_set_slot", "set_entity_data"}
ENCHANTMENT = {n: i for i, n in enumerate(mc.load_registry("enchantment"))}
START_SPRINTING, STOP_SPRINTING = 1, 2      # ServerboundPlayerCommandPacket.Action


class Hands(Actor):
    logged = LOGGED

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.sequence = 0

    def punch(self) -> None:
        self.c.send("punch")

    def attack(self, entity_id: int) -> None:
        self.c.send("attack", varint(entity_id))

    def use_on(self, pos: tuple, hand: int = 0, face: int = UP, cursor: tuple = (0.5, 1.0, 0.5)) -> None:
        self.sequence += 1
        self.c.send("use_item_on", varint(hand) + mc.pack_block_pos(*pos) + varint(face) + struct.pack(">fff", *cursor) +
                    b"\x00\x00" + varint(self.sequence))

    def use(self, hand: int = 0) -> None:
        self.sequence += 1
        self.c.send("use_item", varint(hand) + varint(self.sequence) + struct.pack(">ff", *self.rot))

    def destroy(self, pos: tuple) -> None:
        """What a creative client's left click on a block is: the block goes, the arm swings."""
        self.sequence += 1
        self.c.send("player_action", varint(START_DESTROY) + mc.pack_block_pos(*pos) + bytes([UP]) + varint(self.sequence))
        self.punch()

    # What a survivor's client sends of a block it mines (MultiPlayerGameMode): the start and the
    # end are predictions, with a sequence; giving up is not.
    def destroy_packet(self, action: int, pos: tuple, face: int = UP) -> tuple:
        self.sequence += 1
        return ("player_action", varint(action) + mc.pack_block_pos(*pos) + bytes([face]) + varint(self.sequence))

    def start_destroy(self, pos: tuple, face: int = UP) -> None:
        self.c.send(*self.destroy_packet(START_DESTROY, pos, face))

    def stop_destroy(self, pos: tuple, face: int = UP) -> None:
        self.c.send(*self.destroy_packet(STOP_DESTROY, pos, face))

    def abort_destroy(self, pos: tuple) -> None:
        self.c.send("player_action", varint(ABORT_DESTROY) + mc.pack_block_pos(*pos) + bytes([DOWN]) + varint(0))


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    """The game stands still all the while (pace.py). An arm is a player's, and players tick in a
    frozen game as in any - once a loop of the server, which is what a "tick" is here."""
    steps: list[dict] = []
    lock = Lockstep(console_of(console))
    section = ["setup"]   # the part of the script a step belongs to (--only): "setup" is always played
    a = Hands(port, name_a)
    a.begin(lock)
    lock.place((a,), "swing " + name_a + name_b)
    b = Hands(port, name_b)

    def step(name: str, actions=None, ticks: int = 8, b_alive: bool = True, runs: bool = False, chance: bool = False,
             told: bool = False):
        """`actions`: what B does at the start of which client tick - one callable for
        tick 0, or {tick: callable}. Then log what arrived. `runs`: the game takes ticks in it. {"munch": callable} is done as soon as
        A has heard B eat, once: a client tick is one loop of the server or two, by how soon it answers, and a munch comes with
        every fourth - so what breaks a meal off is done behind the first, and not at a tick of the client's. How many follow
        before the server has read it is not compared.
        `chance`: how much health it takes is a draw of the server's. `told`: each time B is told its health while it is on
        a cooldown is a row."""
        if only and section[0] not in only and section[0] != "setup":
            return
        if callable(actions):
            actions = {0: actions}
        actions = dict(actions or {})
        munch = actions.pop("munch", None)
        broken = munch is not None
        mark_a, mark_b = len(a.log), len(b.log)
        ends = {"A": [], "B": []}   # how much of its log each has had by the end of each tick
        for i in range(ticks):
            if i in actions:
                actions[i]()
            if munch and any(kind == "sound" and mc.Reader(bytes.fromhex(h)).varint() - 1 in EATING for kind, h in a.log[mark_a:]):
                munch()
                munch = None
            if not b_alive:
                lock.leave(b)
            elif b in lock.bots:
                b.tick_end()
            lock.mark()
            ends["A"].append(len(a.log) - mark_a)
            ends["B"].append(len(b.log) - mark_b)
        lock.sync()
        steps.append({"step": name, "part": section[0], "runs": runs, "chance": chance, "told": told, "broken": broken, "ends": ends,
                      "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def mining_ticks(since: int) -> int:
        return sum(1 for name, h in b.log[since:] if name == "level_event" and int(h[:8], 16) in MINING_EVENTS)

    def mine(name: str, start, *then, ticks: int = 8):
        """B's left button on a block: `start` is what it sends first. Then the server counts - a
        tick of mining is a level event of B's own - and B goes by that count: `then` is pairs of
        how many more of them are to come and what B does when they have."""
        if only and section[0] not in only:
            return
        mark_a, mark_b = len(a.log), len(b.log)
        start()
        since = len(b.log)
        for until, action in zip(then[::2], then[1::2]):
            since, marks, had, quiet = len(b.log), 0, 0, 0
            # (A block that should be gone is told no more of: three ticks without a word behind the first.)
            while (now := mining_ticks(since)) < until and quiet < 3:
                quiet = quiet + 1 if now and now == had else 0
                had = now
                b.tick_end()
                lock.mark()
                marks += 1
                if marks > 3 * until + 100:
                    raise SystemExit(f"{name}: {mining_ticks(since)} ticks of mining in {marks} loops, {until} were to come")
            if action:
                action()
        # What the server counts on by itself it counts by its loops, of which nobody is told: the step lasts until the block has
        # gone, or it would be cracked on into the next ones, on either server as far as it has got.
        if goes := getattr(start, "goes", None):
            went, marks = mc.pack_block_pos(*goes()).hex() + "00", 0
            while not any(kind == "block_update" and h == went for kind, h in b.log[since:]):
                b.tick_end()
                lock.mark()
                marks += 1
                if marks > 600:
                    raise SystemExit(f"{name}: the block is there still, {marks} loops after its miner let go")
        for _ in range(ticks):
            b.tick_end()
            lock.mark()
        lock.sync()
        steps.append({"step": name, "section": "mine",
                      "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def join_b():
        b.begin(lock)
        lock.place((b,), "swing " + name_a + name_b)

    def stand_apart():
        target = (a.pos[0] + 6.0, a.pos[2])
        for _ in range(40):
            dx, dz = target[0] - b.pos[0], target[1] - b.pos[2]
            if abs(dx) < 1e-9 and abs(dz) < 1e-9:
                break
            b.move(dx=max(-2.0, min(2.0, dx)), dz=max(-2.0, min(2.0, dz)))
            b.tick_end()
            lock.mark()

    def ground(dx: int, dz: int) -> tuple:
        """The block B's feet would stand on, `dx`, `dz` blocks from the one they do."""
        return (math.floor(b.pos[0]) + dx, math.floor(b.pos[1]) - 1, math.floor(b.pos[2]) + dz)

    def above(pos: tuple) -> tuple:
        return (pos[0], pos[1] + 1, pos[2])

    # (Nothing spawns by itself while this records: a slime of a flat world comes for whoever can be hurt,
    # and a part of this is played in a world that hurts.)
    lock.console("gamerule minecraft:spawn_mobs false")
    step("B joins", join_b, ticks=20)
    step("B walks to six blocks from A", stand_apart)
    step("B looks straight down", lambda: b.look(0.0, 90.0))
    section[0] = "arm"
    step("64 stone into hotbar slot 0", lambda: b.give(36, "kStone", 64))

    # ---- the left button
    step("a punch", b.punch)
    step("two punches in one tick", lambda: (b.punch(), b.punch()))
    step("a punch, another two ticks later: the first swing is not half over", {0: b.punch, 2: b.punch}, ticks=10)
    step("a punch, another five ticks later", {0: b.punch, 5: b.punch}, ticks=12)
    step("a punch, another twelve ticks later", {0: b.punch, 12: b.punch}, ticks=20)
    step("a hit on A: attack, then the punch", lambda: (b.attack(a.entity_id), b.punch()))

    # ---- the right button
    step("stone placed next to B", lambda: b.use_on(ground(1, 0)))
    step("the same click again: the place is taken", lambda: b.use_on(ground(1, 0)))
    step("8 dirt into the off hand, hotbar slot 1 (empty) in the main hand", lambda: (b.give(45, "kDirt", 8), b.select(1)))
    step("dirt placed with the off hand", lambda: b.use_on(ground(0, 1), hand=1))
    step("a click with the empty main hand", lambda: b.use_on(ground(0, -1), hand=0))
    step("a stick into slot 1; clicked on the ground, then used: not a block",
         lambda: (b.give(37, "kStick"), b.use_on(ground(-1, 0)), b.use()))
    step("the off hand emptied, slot 0 (stone) in hand", lambda: (b.give(45, None), b.select(0)))
    step("a click on a block that is out of reach", lambda: b.use_on(ground(40, 0)))

    # ---- breaking: a creative client says which block and punches
    step("the stone broken", lambda: b.destroy(above(ground(1, 0))))
    step("the dirt broken", lambda: b.destroy(above(ground(0, 1))))

    # ---- a drop swings too (LivingEntity.drop), by the same rule
    step("Q, then a punch in the same tick", lambda: (b.action(DROP_ONE), b.punch()), ticks=10)
    step("a punch, Q two ticks later: the item goes, the arm does not", {0: b.punch, 2: lambda: b.action(DROP_ONE)}, ticks=10)
    step("wait: the items come back", ticks=60)

    # ---- a spear has its own attack animation; a vanilla client stabs with it and never punches
    step("a wooden spear into slot 2, selected", lambda: (b.give(38, "kWoodenSpear"), b.select(2)), ticks=30)
    step("a punch with the spear", b.punch, ticks=16)
    step("a stab with the spear", lambda: b.action(STAB), ticks=30)
    step("slot 0 again", lambda: b.select(0))

    # Buckets (BucketItem.use): emptied where B looks, filled from what it looks at - the block
    # east of its feet, so that B itself stays dry (a player that gets into water splashes, at a
    # pitch that is chance). The game stands still: what is poured out stays where it is put.
    beside = (-90.0, 58.3)      # from B's eyes down onto the ground one block east
    step("buckets into slots 3, 4 and 5: water, empty, lava; B looks at the ground beside it",
         lambda: (b.give(39, "kWaterBucket"), b.give(40, "kBucket"), b.give(41, "kLavaBucket"), b.select(3), b.look(*beside)))
    step("the water bucket used: water on the ground beside B", b.use)
    step("the same again, into the source", b.use)
    step("the empty bucket: the water is taken", lambda: (b.select(4), b.use()))
    step("the empty bucket at the ground it left: nothing", b.use)
    step("the empty bucket into the air", lambda: (b.look(0.0, -90.0), b.use()))
    step("the lava bucket", lambda: (b.look(*beside), b.select(5), b.use()))
    step("the lava bucket out of the inventory; the empty one takes the lava, and a full one is put there",
         {0: lambda: b.give(41, None), 2: lambda: (b.select(4), b.use())}, ticks=10)
    step("a water bucket in the off hand, an empty main hand: used with the off hand",
         {0: lambda: (b.give(45, "kWaterBucket"), b.select(8)), 2: lambda: b.use(hand=1)}, ticks=10)
    step("...and taken up again; the off hand emptied, slot 0", {0: lambda: (b.select(4), b.use()), 3: lambda: (b.give(45, None), b.select(0))},
         ticks=10)

    # The bucket of powder snow is a block's item (SolidBucketItem: BlockItem.place with a sound of its own), and
    # an empty bucket takes the snow up again (PowderSnowBlock.pickupBlock: seen to break).
    step("a bucket of powder snow into slot 5, used on the ground east of B: snow",
         {0: lambda: (b.give(41, "kPowderSnowBucket"), b.select(5)), 2: lambda: b.use_on(ground(1, 0))}, ticks=10)
    step("the empty bucket takes it up", lambda: (b.select(4), b.look(*beside), b.use()))
    step("...and takes nothing from the ground it left; slot 0", {0: b.use, 3: lambda: b.select(0)}, ticks=10)

    # Wax and the axe (HoneycombItem.useOn; Item.useOn of a stack whose BLOCK_TRANSFORMER is the
    # axe's): the console stands copper, stairs, a log and a pair of copper chests south of B.
    def stands(dx: int, dz: int, what: str) -> tuple:
        pos = above(ground(dx, dz))
        lock.console(f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:{what}")
        return pos

    spots = {}
    # (A block a tick: in which order one packet names several is a hash set's business.)
    step("the console builds: copper, stairs, a log, old copper, two chests", {
        0: lambda: spots.update(copper=stands(-1, 2, "exposed_copper")),
        1: lambda: spots.update(stairs=stands(0, 2, "waxed_exposed_cut_copper_stairs[facing=east,half=top]")),
        2: lambda: spots.update(log=stands(1, 2, "oak_log[axis=x]")),
        3: lambda: spots.update(old=stands(2, 2, "oxidized_copper")),
        4: lambda: spots.update(left=stands(-1, 3, "exposed_copper_chest[facing=north,type=left]")),
        5: lambda: spots.update(right=stands(0, 3, "exposed_copper_chest[facing=north,type=right]"))}, ticks=12)
    sneak = lambda on: b.c.send("player_input", bytes([0x20 if on else 0]))  # noqa: E731
    step("3 honeycomb, an iron axe and a stick into slots 6, 7 and 8; the honeycomb in hand",
         lambda: (b.give(42, "kHoneycomb", 3), b.give(43, "kIronAxe"), b.give(44, "kStick"), b.select(6)))
    step("honeycomb on the copper: waxed", lambda: b.use_on(spots["copper"]))
    step("honeycomb on waxed copper: nothing", lambda: b.use_on(spots["copper"]))
    step("a stick on it: nothing", lambda: (b.select(8), b.use_on(spots["copper"])))
    step("the axe: the wax comes off", lambda: (b.select(7), b.use_on(spots["copper"])))
    step("the axe again: scraped", lambda: b.use_on(spots["copper"]))
    step("the axe on new copper: nothing", lambda: b.use_on(spots["copper"]))
    step("the axe on waxed stairs", lambda: b.use_on(spots["stairs"]))
    step("...and again", lambda: b.use_on(spots["stairs"]))
    step("the axe on a log: stripped", lambda: b.use_on(spots["log"]))
    step("the axe on a stripped log: nothing", lambda: b.use_on(spots["log"]))
    step("the axe in the off hand, an empty main hand", {0: lambda: (b.give(45, "kIronAxe"), b.select(5)),
                                                         2: lambda: b.use_on(spots["old"], hand=1)}, ticks=10)
    step("a shield in the off hand: the axe in the main hand does nothing",
         {0: lambda: (b.give(45, "kShield"), b.select(7)), 2: lambda: b.use_on(spots["old"])}, ticks=10)
    step("...unless B sneaks", {0: lambda: sneak(True), 2: lambda: b.use_on(spots["old"])}, ticks=10)
    step("the off hand emptied; the axe on the left chest, sneaking: both halves are scraped",
         {0: lambda: b.give(45, None), 2: lambda: b.use_on(spots["left"])}, ticks=10)
    step("honeycomb on the right chest: both halves are waxed", lambda: (b.select(6), b.use_on(spots["right"])))
    step("the axe on the left one: the wax is off both", lambda: (b.select(7), b.use_on(spots["left"])))
    step("B stands up; slot 0", lambda: (sneak(False), b.select(0)))

    # Who is not creative uses up what it uses (ItemStack.consume, ItemUtils.createFilledResult):
    # the console makes B a survivor. (What it mines, and what wears of that, is the section after.)
    step("the console makes B a survivor", lambda: lock.console(f"gamemode survival {name_b}"))
    step("a stone placed by a survivor: one less", lambda: b.use_on(ground(-1, -1)))
    step("a stack out of nothing: not a survivor's", lambda: b.c.send(
        "set_creative_mode_slot", struct.pack(">h", 44) + mc.item_stack(mc.ITEM["kDiamond"], 1)))
    step("its water bucket poured out: an empty bucket in the hand", lambda: (b.look(*beside), b.select(3), b.use()))
    step("...and filled again", b.use)
    step("its bucket of powder snow used: the snow, and an empty bucket in the hand", lambda: (b.select(5), b.use_on(ground(1, 0))))
    step("...which takes the snow up again", b.use)
    step("honeycomb on the old copper: waxed, and one less", lambda: (b.select(6), b.use_on(spots["old"])))
    step("the console makes B an adventurer", lambda: lock.console(f"gamemode adventure {name_b}"))
    step("a stone placed by an adventurer: nothing", lambda: (b.select(0), b.use_on(ground(1, -1))))
    step("its bucket: nothing", lambda: (b.select(3), b.use()))
    step("the console makes B creative again", lambda: (lock.console(f"gamemode creative {name_b}"), b.select(0)))

    # ---- mining (ServerPlayerGameMode): B is given its tools while it may make them, then is a
    # survivor again. The console stands each block north of B; how long B holds on is counted in
    # the server's own ticks of mining (mine()), and every count ends inside a stage of the cracks.
    section[0] = "mine"

    def ench(**levels) -> dict:
        ids = sorted((ENCHANTMENT["minecraft:" + n], lvl) for n, lvl in levels.items())
        return {"kEnchantments": varint(len(ids)) + b"".join(varint(i) + varint(lvl) for i, lvl in ids)}

    def spot(dx: int, what: str) -> tuple:
        return stands(dx, -2, what)

    def hold(what: str, until: int, slot: int, end: str = "stop", dx: int = 0, goes: bool = False):
        """B mines a block of `what` with what is in hotbar `slot` for `until` ticks, then ends it.
        `goes`: it says "done" too early, and the server counts on by itself, until the block has gone."""
        at = {}

        def start():
            at.update(pos=spot(dx, what))
            lock.sync()
            b.select(slot)
            lock.sync()
            # (In one write: the arm swings in the tick the block is begun in, on either server.)
            b.c.send_together(b.destroy_packet(START_DESTROY, at["pos"]), ("punch",))
        if goes:
            start.goes = lambda: at["pos"]
        return start, until, {"stop": lambda: b.stop_destroy(at["pos"]), "abort": lambda: b.abort_destroy(at["pos"]),
                              "none": None}[end]

    def at_once(what: str, slot: int, dx: int = 0):
        """...or lets go in the tick it began: too early, and the block goes when its time is up."""
        at = {}

        def start():
            pos = at["pos"] = spot(dx, what)
            lock.sync()
            b.select(slot)
            lock.sync()
            b.c.send_together(b.destroy_packet(START_DESTROY, pos), b.destroy_packet(STOP_DESTROY, pos))
        start.goes = lambda: at["pos"]
        return (start,)

    PICK, DIAMOND, SHEARS, SWORD, SILK, WORN, LASTING, FAST, HAND = range(9)
    step("B's tools: pickaxes of iron and of diamond, shears, a sword; pickaxes with silk touch, with one use left, "
         "unbreakable, with efficiency", lambda: (
             b.give(36, "kIronPickaxe"), b.give(37, "kDiamondPickaxe"), b.give(38, "kShears"), b.give(39, "kIronSword"),
             b.give(40, "kIronPickaxe", 1, ench(silk_touch=1)), b.give(41, "kIronPickaxe", 1, {"kDamage": varint(249)}),
             b.give(42, "kIronPickaxe", 1, {"kUnbreakable": b""}), b.give(43, "kDiamondPickaxe", 1, ench(efficiency=5)),
             b.give(44, None), b.look(0.0, 90.0)))
    step("the console makes B a survivor to mine", lambda: lock.console(f"gamemode survival {name_b}"))
    # Stone by hand: a 150th a tick. Held to the 108th tick and three more at most, which is 0.72
    # of it and stage 7: the server takes the word of a client that says it is done.
    mine("stone by hand, held until it gives: nothing drops", *hold("stone", 107, HAND))
    mine("stone by hand, given up at a quarter", *hold("stone", 36, HAND, "abort"))
    mine("stone by hand, called done at a quarter: it goes in its time", *hold("stone", 36, HAND, goes=True))
    mine("a torch: at once, and it drops", *hold("torch", 0, HAND, "none"))
    mine("a log by hand", *hold("oak_log", 48, HAND))
    mine("obsidian with a diamond pickaxe: the pickaxe wears", *hold("obsidian", 154, DIAMOND))
    mine("obsidian with an iron pickaxe: as fast, and a hundredth where it was a thirtieth", *hold("obsidian", 100, PICK, "abort"))
    mine("obsidian with efficiency V", *hold("obsidian", 35, FAST))
    mine("stone with an iron pickaxe: cobblestone", *at_once("stone", PICK))
    mine("stone with silk touch: stone", *at_once("stone", SILK))
    mine("stone with a sword: it wears by two, nothing drops", *at_once("stone", SWORD))
    mine("grass with shears: at once, and the grass", *hold("short_grass", 0, SHEARS, "none"))
    mine("glass with a pickaxe: nothing", *at_once("glass", PICK))
    mine("glass with silk touch", *at_once("glass", SILK))
    mine("a pickaxe with one use left: it breaks", *at_once("stone", WORN))
    mine("an unbreakable pickaxe", *at_once("stone", LASTING))
    mine("a torch with the pickaxe: no wear", *hold("torch", 0, PICK, "none"))
    mine("a torch with shears: wear", *hold("torch", 0, SHEARS, "none"))
    # Blocks of two halves: the console stands both, B mines one. A plant drops as B begins on it, while both halves
    # stand (DoublePlantBlock.playerWillDestroy), and the half that goes by itself afterwards drops what no tool gets.
    # (Tall grass by hand leaves seeds one time in eight: not played.)

    def two(what: str, slot: int, until: int = 0, top: bool = False):
        at = {}

        def start():
            pos = above(ground(0, -2))
            up = above(pos)
            lock.console(f"setblock {up[0]} {up[1]} {up[2]} minecraft:{what}[half=upper]")
            lock.console(f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:{what}[half=lower]")
            at.update(pos=up if top else pos)
            lock.sync()
            b.select(slot)
            lock.sync()
            b.c.send_together(b.destroy_packet(START_DESTROY, at["pos"]), ("punch",))
        return start, until, (lambda: b.stop_destroy(at["pos"])) if until else None

    mine("tall grass with shears, by its lower half: grass for both halves", *two("tall_grass", SHEARS))
    mine("...and by its upper half", *two("tall_grass", SHEARS, top=True))
    mine("a sunflower by its lower half", *two("sunflower", HAND))
    mine("a sunflower by its upper half: the lower half leaves it", *two("sunflower", HAND, top=True))
    mine("a small dripleaf with shears", *two("small_dripleaf", SHEARS))
    # A door by hand: a ninetieth a tick.
    mine("a door by its upper half: the lower half leaves it", *two("oak_door", HAND, 65, top=True))
    mine("a door by its lower half", *two("oak_door", HAND, 65))
    # (Off the ground a block takes five times as long - and is not played: a vanilla server moves a player by
    # itself too, every tick (LivingEntity.travel: a player's MoveSimulationType), and whether it is on the ground is
    # what that found unless a packet of the same tick said otherwise. A bot that says "in the air" and stands is on
    # the ground a tick later; one that says so every tick is late for a loop now and then.)
    # A second block begun while the first is counted: the first is told again, the second counts.
    # (Stone both, a stage of its cracks fifteen ticks long: a bot that is late for a loop is still in it.)
    mine("stone begun, then another beside it, which is held until it gives",
         lambda: (spot(1, "stone"), lock.sync(), hold("stone", 0, HAND, dx=0)[0]()), 20,
         lambda: b.start_destroy(above(ground(1, -2))),
         110, lambda: b.stop_destroy(above(ground(1, -2))))
    mine("a block that is out of reach", lambda: b.start_destroy(above(ground(40, 0))))
    mine("a block that is none", lambda: (lock.console("setblock {} {} {} minecraft:air".format(*above(ground(0, -2)))),
                                          lock.sync(), b.c.send_together(b.destroy_packet(START_DESTROY, above(ground(0, -2))),
                                                                         b.destroy_packet(STOP_DESTROY, above(ground(0, -2))))))
    # Effects: haste is a fifth more a level - stone in half the time under haste V - and mining
    # fatigue leaves three tenths a level: glass, a tenth of a block a tick by hand, takes eleven times as long under II.
    step("the console gives B haste V", lambda: lock.console(f"effect give {name_b} haste 600 4"))
    mine("stone by hand under haste V: in half the time", *hold("stone", 53, HAND))
    step("...and mining fatigue II in its place", lambda: (lock.console(f"effect clear {name_b}"),
                                                           lock.console(f"effect give {name_b} mining_fatigue 600 1")))
    mine("glass by hand under mining fatigue II", *hold("glass", 79, HAND))
    mine("...called done at a third: it goes in its time", *hold("glass", 36, HAND, goes=True))
    step("B's effects are taken off", lambda: lock.console(f"effect clear {name_b}"))
    step("the console makes B an adventurer to mine", lambda: lock.console(f"gamemode adventure {name_b}"))
    mine("an adventurer mines nothing", *hold("stone", 0, HAND, "stop"))
    step("the console makes B creative to mine", lambda: lock.console(f"gamemode creative {name_b}"))
    mine("a creative sword breaks nothing", *hold("stone", 0, SWORD, "none"))
    mine("a creative pickaxe breaks at once, drops nothing and does not wear", *hold("stone", 0, PICK, "none"))
    mine("a creative player breaks a door by its upper half: nothing drops", *two("oak_door", HAND, top=True))
    mine("...and a sunflower", *two("sunflower", HAND, top=True))
    # ---- hits (Player.attack): B is a survivor with a hotbar of weapons, and what it hits is a pig
    # the console stands east of it, where the steps before left nothing standing - one that has its wits (a mob without them is not moved by a
    # blow on a vanilla server: LivingEntity.aiStep travels only what isEffectiveAi) but no speed to
    # walk off with, and health for a hundred hits. The game stands still, so between two hits it is
    # let run a second: a mob's cooldown is counted in its own ticks. An arm is as strong as it has
    # rested, in its player's ticks - loops of the server, of which a step's marks are one or two
    # each: a hit is either rested for longer than any arm needs, or dealt in one write with the
    # punch that tires it.
    section[0] = "hit"
    home = tuple(b.pos)
    swine = "@e[tag=swhit,limit=1]"
    EAST = -90.0        # the yaw of who looks east: where the pigs stand, `dz` blocks along and `dx` beside

    def sty(dx: float, dz: float, tag: str = "swhit", what: str = "pig") -> None:
        lock.console(f'summon {what} {home[0] + dz} {home[1]} {home[2] + dx} {{Tags:["{tag}","swall"],Health:400f,'
                     'attributes:[{id:"minecraft:max_health",base:400d},{id:"minecraft:movement_speed",base:0d}]}')

    def rest(name: str = "the game runs a second", ticks: int = 20, who: str = swine):
        """The game takes `ticks` ticks; the pig is stood where it was first."""
        def run():
            lock.console(f"tp {who} {home[0] + 1.5} {home[1]} {home[2]}")
            lock.sync()
            lock.run(ticks)
        rests.append(name)      # (a step is known by its name: each of these has a number)
        step(f"{name} ({len(rests)})", run, ticks=2, runs=True)

    def away(tag: str) -> None:
        """What has such a tag is taken far off, to stand there: not out of the world - what falls from it is
        hurt for as long as it has health, and whoever is near where it falls is told."""
        lock.console(f"tp @e[tag={tag}] {home[0] + 300.5} {home[1]} {home[2]}")

    def hit(target=None):
        b.attack(target if target is not None else pig["id"])
        b.punch()

    def tired_hit(target=None):
        """A punch, and the hit in the same loop: an arm that has not rested a tick."""
        b.c.send_together(("punch",), ("attack", varint(target if target is not None else pig["id"])), ("punch",))

    def newest(of_type: str) -> int:
        """The entity B was shown last of a type: what the console has just summoned."""
        want = mc.ENTITY_TYPE[of_type]
        for name, h in reversed(b.log):
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(h))
                eid = r.varint()
                r.take(16)
                if r.varint() == want:
                    return eid
        raise SystemExit(f"B was shown no {of_type}")

    pig = {}
    rests: list = []
    SWORD_, SHARP, KNOCK, FIRE, AXE, SMITE, WORN_, EDGE, FIST = range(9)
    step("B's weapons: an iron sword, a diamond one with sharpness III, swords with knockback II, fire aspect, smite II, "
         "one use left, sweeping edge III, an axe", lambda: (
             b.give(36, "kIronSword"), b.give(37, "kDiamondSword", 1, ench(sharpness=3)),
             b.give(38, "kIronSword", 1, ench(knockback=2)), b.give(39, "kIronSword", 1, ench(fire_aspect=1)),
             b.give(40, "kIronAxe"), b.give(41, "kIronSword", 1, ench(smite=2, bane_of_arthropods=3)),
             b.give(42, "kIronSword", 1, {"kDamage": varint(249)}), b.give(43, "kIronSword", 1, ench(sweeping_edge=3)),
             b.give(44, None), b.give(45, None), b.select(FIST), b.look(EAST, 0.0)))
    # What is worn goes on by a right click (Equippable.swapWithEquipmentSlot): a helmet from the off hand -
    # while B may still make one. (A creative player keeps what it put on in its hand as well.)
    step("a golden helmet in B's off hand, used: it is on its head", {0: lambda: b.give(45, "kGoldenHelmet"), 4: lambda: b.use(1)},
         ticks=12)
    step("...and a leather one over it: they change places", {0: lambda: b.give(45, "kLeatherHelmet"), 4: lambda: b.use(1)}, ticks=12)
    step("the same again: nothing", lambda: (b.give(45, "kLeatherHelmet"), b.use(1)), ticks=8)
    step("B's off hand and head are empty again", lambda: (b.give(45, None), b.give(5, None)), ticks=6)
    step("the console: nothing lies about; a world that hurts, two survivors, a pig east of B", lambda: (
        lock.console("kill @e[type=item]"), lock.console("difficulty normal"), lock.console("gamerule minecraft:natural_health_regeneration false"),
        lock.console(f"gamemode survival {name_a}"), lock.console(f"gamemode survival {name_b}"), sty(0.0, 1.5)), ticks=12)
    pig["id"] = newest("kPig") if not only or "hit" in only else 0
    rest("the pig stands")
    step("a fist, rested: a point, and the pig thrown back", hit)
    rest()
    step("a fist that has not rested: a fifth of a point", tired_hit)
    rest()
    # (An arm that has begun to swing begins anew when it is more than half done - SwingState.startIfAble: four of its player's ticks -,
    # and a client tick is one of those or two: the second hit is dealt when the first swing is over on either server.)
    step("a hit within the cooldown of another: nothing more", {0: hit, 8: tired_hit}, ticks=15)
    rest()
    step("an iron sword, rested: six, and a sweep of nobody", {0: lambda: b.select(SWORD_), 20: hit}, ticks=28)
    rest()
    step("...not rested: no sweep", tired_hit)
    rest()
    step("an axe: nine, and it wears by two", {0: lambda: b.select(AXE), 30: hit}, ticks=38)
    rest()
    step("sharpness III on a diamond sword: seven and two, and the stars of it", {0: lambda: b.select(SHARP), 20: hit}, ticks=28)
    rest()
    step("...not rested: the two are a twenty-fifth too", tired_hit)
    rest()
    step("smite on a pig: nothing of it", {0: lambda: b.select(SMITE), 20: hit}, ticks=28)
    rest()
    step("knockback II: thrown a block further", {0: lambda: b.select(KNOCK), 20: hit}, ticks=28)
    rest()
    step("a sprinter's hit: thrown further, and it sprints no more",
         {0: lambda: (b.select(FIST), b.c.send("player_command", varint(b.entity_id) + varint(START_SPRINTING) + varint(0))),
          20: hit}, ticks=28)
    rest()
    # A critical hit: B is off the ground and coming down when it lands (its packets say so - one a loop).
    step("a fist from the air, coming down: half as much again",
         {0: lambda: b.move(dy=1.0, ground=False),
          20: lambda: (b.move(dy=-0.5, ground=False), hit()),
          22: lambda: b.move(dy=-0.5, ground=True)}, ticks=30)
    rest()
    step("a sword from the air: critical, and no sweep",
         {0: lambda: (b.select(SWORD_), b.move(dy=1.0, ground=False)),
          20: lambda: (b.move(dy=-0.5, ground=False), hit()),
          22: lambda: b.move(dy=-0.5, ground=True)}, ticks=30)
    rest()
    # Effects on a hit: strength is three points a level and weakness four off (attack_damage); who
    # is blind hits nobody critically.
    step("the console gives B strength II", lambda: lock.console(f"effect give {name_b} strength 600 1"), ticks=6)
    step("a fist under strength II: seven", {0: lambda: b.select(FIST), 20: hit}, ticks=28)
    rest()
    step("the console gives B weakness in its place", lambda: (lock.console(f"effect clear {name_b}"),
                                                              lock.console(f"effect give {name_b} weakness 600 0")), ticks=6)
    step("a fist under weakness: nothing", {20: hit}, ticks=28)
    rest()
    step("the console makes B blind", lambda: (lock.console(f"effect clear {name_b}"),
                                               lock.console(f"effect give {name_b} blindness 600 0")), ticks=6)
    step("a blind fist from the air: no more than from the ground",
         {0: lambda: b.move(dy=1.0, ground=False),
          20: lambda: (b.move(dy=-0.5, ground=False), hit()),
          22: lambda: b.move(dy=-0.5, ground=True)}, ticks=30)
    rest()
    step("B's effects are taken off", lambda: lock.console(f"effect clear {name_b}"), ticks=6)
    # Bane of arthropods: two and a half points a level more on a spider, and slowness IV for a time
    # that is drawn - which whoever sees it sees by its colour. (A spider without its wits: one with
    # them comes for B.)
    step("the console stands a spider beside the pig", lambda: lock.console(
        f'summon spider {home[0] + 1.5} {home[1]} {home[2] + 1.6} {{Tags:["swbug","swall"],NoAI:1b}}'), ticks=6)
    step("bane of arthropods III on a spider: thirteen and a half, and it is slowed",
         {0: lambda: b.select(SMITE), 20: lambda: hit(newest("kSpider"))}, ticks=28)
    step("the spider is taken away", lambda: (away("swbug"), b.select(FIST)), ticks=4)
    rest()
    step("a sword with one use left: it breaks", {0: lambda: b.select(WORN_), 20: hit}, ticks=28)
    rest()
    # A sweep takes what stands about the victim: a second pig beside the first.
    step("the console stands a second pig beside the first", lambda: sty(1.0, 1.5, "swside"), ticks=6)
    step("sweeping edge III: the pig beside it takes five and a half", {0: lambda: b.select(EDGE), 20: hit}, ticks=28)
    step("the second pig is taken away", lambda: away("swside"), ticks=4)
    rest()
    step("a pig out of reach: nothing", {0: lambda: (lock.console(f"tp {swine} {home[0] + 9.5} {home[1]} {home[2]}"), b.select(FIST)),
                                        20: hit}, ticks=28)
    rest()
    step("a spear in the hand: a hit with it is none", {0: lambda: (b.give(44, "kWoodenSpear"), b.select(FIST)), 30: hit,
                                                        34: lambda: b.give(44, None)}, ticks=40)
    rest()
    # Fire aspect, last of what the pig takes: it burns for four seconds of the game.
    step("fire aspect: the pig is alight", {0: lambda: b.select(FIRE), 20: hit}, ticks=28)
    rest("the game runs: the pig burns, a point a second", ticks=45)
    rest("...and goes out", ticks=60)
    # Armor (LivingEntity.getDamageAfterArmorAbsorb, getDamageAfterMagicAbsorb): a pig in diamond, with
    # protection IV on its chest - and thorns there, of a level that never fails (its chance is 15 % a
    # level): what it takes of the hand that hit it is a draw, the wear of the piece is not.
    shell = "@e[tag=swshell,limit=1]"
    step("the first pig goes; one in diamond armor stands there", lambda: (
        lock.console(f"tp {swine} {home[0] + 30.5} {home[1]} {home[2]}"),
        lock.console(f'summon pig {home[0] + 1.5} {home[1]} {home[2]} {{Tags:["swshell","swall"],Health:400f,'
                     'attributes:[{id:"minecraft:max_health",base:400d},{id:"minecraft:movement_speed",base:0d}],'
                     'equipment:{head:{id:"minecraft:diamond_helmet"},legs:{id:"minecraft:diamond_leggings"},'
                     'feet:{id:"minecraft:diamond_boots"},chest:{id:"minecraft:diamond_chestplate",components:'
                     '{"minecraft:enchantments":{"minecraft:protection":4,"minecraft:thorns":7}}}}}')), ticks=8)
    pig["plain"] = pig["id"]
    pig["id"] = newest("kPig") if not only or "hit" in only else 0
    rest("the armored pig stands", who=shell)
    step("an axe on diamond with protection IV: nine come to little; thorns strike back, and the chestplate wears",
         {0: lambda: b.select(AXE), 30: hit}, ticks=40, chance=True)
    rest(who=shell)
    step("a fist on it: little gets through", {0: lambda: b.select(FIST), 20: hit}, ticks=28, chance=True)
    rest(who=shell)
    step("the pig in armor goes", lambda: lock.console(f"tp {shell} {home[0] + 40.5} {home[1]} {home[2]}"), ticks=4)
    # A player: A stands six blocks west, in reach of a hand that reaches three and three more.
    step("B looks at A", lambda: (b.select(FIST), b.look(90.0, 0.0)), ticks=24)
    step("a fist on A: a point, and A thrown back", lambda: hit(a.entity_id), ticks=24)
    step("...not rested", lambda: tired_hit(a.entity_id), ticks=24)
    step("knockback II on A", {0: lambda: b.select(KNOCK), 20: lambda: hit(a.entity_id)}, ticks=44)
    step("A is creative: no hit at all", {0: lambda: lock.console(f"gamemode creative {name_a}"), 20: lambda: hit(a.entity_id)},
         ticks=30)
    # ...and puts on iron while it may make it: a chestplate with protection II, a helmet. Armor wears by a hit.
    step("A in iron, a survivor again", {0: lambda: (a.give(6, "kIronChestplate", 1, ench(protection=2)), a.give(5, "kIronHelmet")),
                                         6: lambda: lock.console(f"gamemode survival {name_a}")}, ticks=14)
    step("an axe on A in iron: nine come to less, and both pieces wear by two", {0: lambda: b.select(AXE), 30: lambda: hit(a.entity_id)},
         ticks=40)
    step("a tired fist on A in iron: of a light hit armor keeps more", lambda: tired_hit(a.entity_id), ticks=24)
    # A shield (BLOCKS_ATTACKS): held up for a quarter of a second it takes what comes from before its
    # holder - heard, at a pitch that is drawn - wears by what it took of three points and more, and
    # an axe puts it down for five seconds. A is given one while it may make it, and looks at B.
    step("A is given a shield, and is a survivor again", {
        0: lambda: lock.console(f"gamemode creative {name_a}"),
        4: lambda: (a.give(45, "kShield"), a.look(EAST, 0.0)),
        8: lambda: lock.console(f"gamemode survival {name_a}")}, ticks=14)
    step("A raises it; a fist on it: kept off, and heard", {0: lambda: (a.use(1), b.select(FIST)), 20: lambda: hit(a.entity_id)}, ticks=30)
    step("a sword on it: six kept off, and the shield wears by seven", {0: lambda: b.select(SWORD_), 20: lambda: hit(a.entity_id)}, ticks=30)
    step("an axe on it: the shield is down, and not to be raised for five seconds",
         {0: lambda: b.select(AXE), 30: lambda: hit(a.entity_id), 34: lambda: a.use(1)}, ticks=40)
    step("...which pass", ticks=110)
    step("A turns its back and raises the shield: a fist from behind is a fist",
         {0: lambda: (a.look(90.0, 0.0), b.select(FIST)), 2: lambda: a.use(1), 20: lambda: hit(a.entity_id),
          26: lambda: a.action(RELEASE_USE)}, ticks=32)
    step("A is creative for the rest", lambda: lock.console(f"gamemode creative {name_a}"), ticks=6)
    step("B looks east again", lambda: (b.select(FIST), b.look(EAST, 0.0)), ticks=6)
    # The mace (MaceItem): a blow that comes down on its victim is harder by how far - four points a block
    # for the first three, two a block up to eight - is heard, shakes the ground (level event 2013), stops
    # its dealer's fall and throws what stands about the victim. B is given three while it may make them.
    MACE, DENSE, WINDY = 0, 1, 2
    pig["id"] = pig.get("plain", 0)
    SPEAR, LUNGE = 3, 4
    step("B's maces - one plain, one with density III, one with wind burst I - and spears of iron, one with lunge II", {
        0: lambda: (lock.console(f"gamemode creative {name_b}"), b.look(EAST, 0.0)),
        4: lambda: (b.give(36, "kMace"), b.give(37, "kMace", 1, ench(density=3)), b.give(38, "kMace", 1, ench(wind_burst=1)),
                    b.give(39, "kIronSpear"), b.give(40, "kIronSpear", 1, ench(lunge=2))),
        8: lambda: (lock.console(f"gamemode survival {name_b}"), b.select(MACE))}, ticks=14)
    rest("the first pig is back", who=swine)

    def smash(height: float, slot: int, name: str, **more):
        """B is `height` blocks up for a loop, comes down to half a block over the ground and hits there."""
        step(name, {0: lambda: b.select(slot),
                    46: lambda: b.move(dy=height + 0.5, ground=False),
                    48: lambda: (b.move(dy=-height, ground=False), hit()),
                    50: lambda: b.move(dy=-0.5, ground=True)}, ticks=58, **more)
        rest()

    step("a mace from the ground: six, and slow", {0: lambda: b.select(MACE), 46: hit}, ticks=54)
    rest()
    smash(2.0, MACE, "a mace from two blocks up: eight more, half as much again, and the ground shakes")
    step("the console stands a pig beside the first again", lambda: sty(1.5, 2.5, "swnear"), ticks=6)
    smash(2.0, MACE, "...with a pig beside its victim: that one is thrown")
    smash(6.0, MACE, "from six blocks: eighteen more, a heavier sound, twice the throw")
    smash(2.0, DENSE, "density III: a point and a half more a block")
    step("the pig beside it is taken away", lambda: away("swnear"), ticks=4)
    smash(2.0, WINDY, "wind burst: a burst of wind where B is, which throws everything about")
    # The spear (26.x: no class - the components PIERCING_WEAPON, KINETIC_WEAPON, ATTACK_RANGE, and a
    # MINIMUM_ATTACK_CHARGE of all of it): a stab (player_action STAB) hits everything along the look
    # between two blocks and four and a half; held out (use_item), it touches what its holder runs at,
    # by how fast. The pig stands three blocks east, and B looks down at its middle.
    at_pig = (EAST, 21.3)

    def far(name: str = "the pig stands three blocks off", ticks: int = 20):
        def run():
            lock.console(f"tp {swine} {home[0] + 3.0} {home[1]} {home[2]}")
            lock.sync()
            lock.run(ticks)
        rests.append(name)
        step(f"{name} ({len(rests)})", run, ticks=2, runs=True)

    stab = lambda: b.action(STAB)  # noqa: E731
    far()
    step("a stab, rested: the arm's three, and the pig thrown", {0: lambda: (b.select(SPEAR), b.look(*at_pig)), 30: stab}, ticks=38)
    far()
    step("a stab too soon after another: none", {0: stab, 3: stab}, ticks=12)
    far()
    step("a stab into the air: heard and seen, no more", {0: lambda: b.look(EAST, -60.0), 30: stab, 34: lambda: b.look(*at_pig)}, ticks=40)
    step("the console stands a pig behind the first", lambda: lock.console(
        f'summon pig {home[0] + 4.2} {home[1]} {home[2]} {{Tags:["swline","swall"],Health:400f,'
        'attributes:[{id:"minecraft:max_health",base:400d},{id:"minecraft:movement_speed",base:0d}]}'), ticks=6)
    far()
    step("a stab through two pigs", {20: stab}, ticks=30)
    step("the pig behind is taken away", lambda: away("swline"), ticks=4)
    far()
    # Held out: after the weapon's delay (twelve ticks) what stands before it is touched - once, for the
    # game's time stands - by the speed its holder has in that tick. B raises it looking away, and
    # then comes on half a block in the tick it turns to the pig: ten blocks a second.
    step("the spear held out, and B comes at the pig: hurt by the speed of it, and thrown",
         {0: lambda: b.look(EAST, -60.0), 2: b.use, 30: lambda: b.move_rot(0.5, 0.0, *at_pig), 36: lambda: b.action(RELEASE_USE),
          38: lambda: b.move_rot(-0.5, 0.0, *at_pig)}, ticks=44)
    far()
    step("held out by one that stands: touched, and nothing", {0: b.use, 30: lambda: b.action(RELEASE_USE)}, ticks=36)
    far()
    step("lunge II: after the stab B is thrown the way it looks, and the spear wears by two",
         {0: lambda: b.select(LUNGE), 30: stab}, ticks=40)
    step("the first pig goes again", lambda: (lock.console(f"tp {swine} {home[0] + 30.5} {home[1]} {home[2]}"), b.look(EAST, 0.0)),
         ticks=4)
    step("the console: the pigs go, B is creative again and its hotbar empty", lambda: (
        away("swall"), lock.console(f"gamemode creative {name_b}"),
        b.look(0.0, 90.0), b.select(0), *(b.give(slot, None) for slot in range(36, 45))), ticks=10)
    # (A peaceful world heals by a player's own count of ticks: a step of the setup, where health is not compared.)
    section[0] = "setup"
    step("the console: the world is peaceful again", lambda: (
        lock.console("difficulty peaceful"), lock.console("gamerule minecraft:natural_health_regeneration true")), ticks=4)

    # ---- eating (Consumable, LivingEntity's "using item"): thirty-two of the eater's ticks - forty
    # for honey - with the hand state shown, the munching heard, and at the end what is left of it.
    # B is given its food while it may make it. (Who is full eats what can always be eaten: to be
    # hungry takes a long run - tools/vanilla/command_probe.py, section food.)
    section[0] = "eat"
    stood = tuple(b.pos)      # (where the chorus fruit takes it from, and the console back to)

    def potion(kind: int = None, effects: tuple = ()) -> dict:
        """PotionContents: a potion of the registry or none, no colour, custom effects - (effect, amplifier, ticks),
        shown as an effect is, nothing under them - no name."""
        return {"kPotionContents": (b"\x01" + varint(kind) if kind is not None else b"\x00") + b"\x00" + varint(len(effects)) +
                b"".join(varint(mc.EFFECT[e]) + varint(amp) + varint(ticks) + b"\x00\x01\x01\x00" for e, amp, ticks in effects) + b"\x00"}

    unseen = lambda: lock.console(f"effect clear {name_b}")       # noqa: E731
    SWIFTNESS, HARMING = 13, 26         # minecraft:potion, by id (the jar's order)
    # (The stew is one of night vision for five seconds - SuspiciousStewEffects: an effect and its ticks.)
    step("B is given food", lambda: (b.give(36, "kApple", 3),
                                     b.give(37, "kSuspiciousStew", 1, {"kSuspiciousStewEffects": varint(1) + varint(mc.EFFECT["kNightVision"]) + varint(100)}),
                                     b.give(38, "kHoneyBottle", 2),
                                     b.give(39, "kGoldenApple", 5), b.give(40, "kMilkBucket"), b.give(41, "kChorusFruit", 2),
                                     b.give(42, "kEnchantedGoldenApple"), b.give(43, "kPotion", 1, potion(SWIFTNESS, (("kJumpBoost", 1, 200),))),
                                     b.give(44, "kOminousBottle", 1, {"kOminousBottleAmplifier": varint(2)}),
                                     b.give(45, None), b.select(0)))
    step("a creative player eats an apple, and has as many", b.use, ticks=45)
    # Sweet berries are a block item that is food: a click on stone - where no bush stands - begins to eat them
    # (BlockItem.useOn: "super.use"), and no use_item follows it; on grass a bush is planted. B holds the sprint
    # key as it does so, as one would to run.
    stone, plot = ground(1, -2), ground(-1, 2)
    step("the console lays a stone", lambda: lock.console("setblock {} {} {} minecraft:stone".format(*stone)))
    step("B has sweet berries in its off hand", lambda: b.give(45, "kSweetBerries", 4))
    step("B holds the sprint key", lambda: (b.c.send("player_command", varint(b.entity_id) + varint(START_SPRINTING) + varint(0)),
                                            b.c.send("player_input", bytes([0x01 | 0x40]))))
    step("sweet berries on stone are eaten", lambda: b.use_on(stone, hand=1), ticks=40)
    # (Where the parts before have planted one already it is another meal, which is broken off.)
    step("...and on grass a bush is planted", {0: lambda: b.use_on(plot, hand=1), "munch": lambda: b.action(RELEASE_USE)})
    step("B lets go of the sprint key", lambda: (b.c.send("player_input", bytes([0])),
                                                 b.c.send("player_command", varint(b.entity_id) + varint(STOP_SPRINTING) + varint(0))))
    step("the console takes the bush away", lambda: lock.console("setblock {} {} {} minecraft:air".format(*above(plot))))
    step("B has no berries again", lambda: b.give(45, None))
    step("the console takes the stone away", lambda: lock.console("setblock {} {} {} minecraft:grass_block".format(*stone)))
    # What gives effects, while B may make it - whom nothing hurts is given effects like anybody. Every
    # effect is taken off again in the step that gave it: how long one lasts is counted in its holder's
    # ticks, which are loops of its server.
    step("poisoned, it drinks honey: the poison is off", {0: lambda: (lock.console(f"effect give {name_b} poison 600"), b.select(2)),
                                                          4: b.use, 52: unseen}, ticks=58)
    step("an enchanted golden apple: regeneration, resistance, fire resistance, absorption",
         {0: lambda: b.select(6), 2: b.use, 40: unseen}, ticks=46)
    step("a potion of swiftness with a leap in it: both, each for its time", {0: lambda: b.select(7), 2: b.use, 40: unseen}, ticks=46)
    step("an ominous bottle of the third strength: a bad omen, heard by all", {0: lambda: b.select(8), 2: b.use, 40: unseen}, ticks=46)
    step("B is given what a survivor will use: a potion of harming, a totem",
         lambda: (b.give(42, None), b.give(43, "kPotion", 1, potion(HARMING)), b.give(44, "kTotemOfUndying"), b.select(0)))
    # A cake is eaten where it stands (CakeBlock.eat): a slice a click, by who may eat.
    cake = above(ground(-1, -2))
    step("the console stands a cake", lambda: lock.console("setblock {} {} {} minecraft:cake".format(*cake)))
    # (What is in a hand is told in its player's own tick, behind the level's: another slot and what is done with it, sent one behind the
    # other, are read in one loop or in two, and are told in the one order or the other. So the hand first, and then the rest.)
    step("a creative player takes a slice", {0: lambda: b.select(6), 3: lambda: b.use_on(cake)}, ticks=11)
    step("...and with the off hand none", lambda: b.use_on(cake, hand=1))
    step("the console makes B a survivor to eat", lambda: lock.console(f"gamemode survival {name_b}"))
    step("full: an apple is not begun", lambda: (b.select(0), b.use()), ticks=12)
    step("...and no slice taken", lambda: (b.select(6), b.use_on(cake)))
    step("the console takes the block under the cake", lambda: lock.console(
        "setblock {} {} {} minecraft:air".format(cake[0], cake[1] - 1, cake[2])))
    step("...and puts it back", {0: lambda: lock.console("setblock {} {} {} minecraft:grass_block".format(cake[0], cake[1] - 1, cake[2])),
                                 3: lambda: b.select(0)}, ticks=11)
    step("a golden apple can always be eaten: regeneration and four hits in store",
         {0: lambda: (b.select(3), b.use()), 40: unseen}, ticks=46)
    step("a stew leaves its bowl where it was, and its eater seeing in the dark", {0: lambda: (b.select(1), b.use()), 40: unseen}, ticks=46)
    step("honey: forty ticks, and a bottle beside the other", lambda: (b.select(2), b.use()), ticks=55)
    step("milk is drunk for its bucket, and takes every effect off",
         {0: lambda: (lock.console(f"effect give {name_b} speed 600 1"), lock.console(f"effect give {name_b} night_vision 600"),
                      lock.console(f"effect give {name_b} absorption 600"), b.select(4)), 4: b.use}, ticks=48)
    step("a potion of harming: six points, by its drinker's own hand", {0: lambda: b.select(7), 2: b.use}, ticks=46)
    # A totem in a hand, and a hit that would be the end: one point of health, the totem gone, and what it gives.
    step("a totem keeps death off", {0: lambda: b.select(8), 3: lambda: lock.console(f"damage {name_b} 100"), 10: unseen}, ticks=16)
    step("the console heals B again", lambda: lock.console(f"effect give {name_b} instant_health 1 5"), ticks=6)
    step("another slot ends it", {0: lambda: (b.select(3), b.use()), "munch": lambda: b.select(0)}, ticks=45)
    step("letting go ends it", {0: lambda: (b.select(3), b.use()), "munch": lambda: b.action(RELEASE_USE)}, ticks=45)
    step("throwing one of four away does not: another is eaten",
         {0: lambda: (b.select(3), b.use()), "munch": lambda: b.action(DROP_ONE), 40: unseen, 44: lambda: lock.console("kill @e[type=minecraft:item]")}, ticks=50)
    step("the other hand ends it", {0: b.use, "munch": lambda: b.action(SWAP_HANDS)}, ticks=45)
    step("eaten with the off hand", {0: lambda: b.use(1), 40: unseen}, ticks=46)
    step("an adventurer eats too", {0: lambda: lock.console(f"gamemode adventure {name_b}"), 3: lambda: b.use(1), 44: unseen}, ticks=50)
    # Chorus fruit: somewhere else within eight blocks - where is each server's own draw - told to
    # everyone with the particles of the way (entity event 46, level event 2017) and a sound; and
    # not again for a second (cooldown, which runs out by itself). The console takes B back.
    step("chorus fruit takes its eater elsewhere", {0: lambda: b.select(5), 3: b.use, 40: b.use}, ticks=75)
    step("the console takes B back", lambda: lock.console("tp {} {} {} {}".format(name_b, *stood)), ticks=10)
    # ...and when that second is over, by the eater's own ticks (ItemCooldowns.tick: the end of Player.tick, so the tick of
    # the last bite is the first of the twenty). The fruit fills who was hungry, and one who could be healthier heals in
    # every tenth tick from there (FoodData.tick, the end of the same ticks): in the tenth, and in the twentieth, whose
    # `cooldown` comes ahead of it - so it is told its health twice between the two, the fruit's own among them. (Hungry:
    # eighty ticks of 0.005 * 235 are 94, a point for each four of them, and what tired B before adds no more than four:
    # the twenty it has in store and three or four of its food. Sixteen or seventeen and the fruit's four are twenty.)
    step("B is hungry", lambda: (lock.console("difficulty easy"), lock.console(f"effect give {name_b} hunger 4 234")), ticks=90)
    step("...and could be healthier", lambda: lock.console(f"attribute {name_b} minecraft:max_health base set 40"))
    step("a chorus fruit's second, by the ticks B heals in", {0: lambda: b.select(5), 3: b.use}, ticks=75, told=True)
    step("the console takes B back again, and the world is peaceful", lambda: (
        lock.console("tp {} {} {} {}".format(name_b, *stood)), lock.console(f"attribute {name_b} minecraft:max_health base set 20"),
        lock.console("difficulty peaceful")), ticks=10)
    step("the console makes B creative after eating", lambda: (lock.console(f"gamemode creative {name_b}"), b.select(0)))
    # ---- what else is used in a hand: books, a horn, a compass on a lodestone, a spyglass, the debug stick
    def tracker(x: int, y: int, z: int, tracked: bool = True, dimension: str = "minecraft:overworld") -> dict:
        return {"kLodestoneTracker": b"\x01" + mc.mc_str(dimension) + mc.pack_block_pos(x, y, z) + bytes([tracked])}

    def survivor(on: bool) -> None:
        lock.console(f"gamemode {'survival' if on else 'creative'} {name_b}")

    def without(slot: int, item: str, component: str) -> None:
        """A stack whose item's own component is taken away."""
        b.c.send("set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(mc.ITEM[item], 1, {}, (component,)))

    section[0] = "book"

    def written(slot: int, pages: list, title: str | None = None):
        return lambda: b.c.send("edit_book", varint(slot & 0xFFFFFFFF) + varint(len(pages)) + b"".join(mc.mc_str(p) for p in pages) +
                                (b"\x00" if title is None else b"\x01" + mc.mc_str(title)))
    step("books: B has some to write in", lambda: (
        [b.give(slot, None) for slot in range(9, 46)], b.give(36, "kWritableBook"), b.give(37, "kStone", 5), b.give(45, "kWritableBook"),
        b.give(9, "kWritableBook"), b.give(38, "kWritableBook", 1, {"kCustomName": mc.nbt("Diary"), "kRarity": varint(2)}), b.select(0)))
    step("books: a book and quill is opened", b.use)
    step("books: two pages are written into it", written(0, ["First.", "\u00e9\u4e16\U0001f600 \u00a74 \"quoted\"\nand a line"]))
    step("books: it is opened again", b.use)
    step("books: all of its pages are taken out", written(0, []))
    step("books: into a slot that is not in the hand, and one there is not", lambda: (written(9, ["x"])(), written(-1, ["x"])(), written(41, ["x"])()))
    step("books: into a stone", written(1, ["x"]))
    step("books: into the one in the off hand", written(40, ["off", ""]))
    step("books: one with a name is signed", written(2, ["Dear diary,", "nothing."], "My days"))
    step("books: it is opened", lambda: (b.select(2), b.use()))
    step("books: a signed one is not written in", written(2, ["again"], "Again"))
    step("books: one is signed with no title and no pages", written(0, [], ""))
    text = lambda *pages: varint(len(pages)) + b"".join(mc.nbt(p) + b"\x00" for p in pages)      # noqa: E731
    book = lambda resolved, *pages: {"kWrittenBookContent": mc.mc_str("T") + b"\x00" + mc.mc_str("Who") + varint(1) + text(*pages) + bytes([resolved])}  # noqa: E731
    step("books: one that nobody has resolved is opened with the off hand", lambda: (
        b.give(45, "kWrittenBook", 1, book(False, "plain", {"text": "red", "color": "red", "extra": ["", "b"]})), b.use(1)))
    step("books: and opened again", lambda: b.use(1))
    step("books: a book and quill with a written one's pages, a stone with them", lambda: (
        b.give(36, "kWritableBook", 1, book(False, "p")), b.give(37, "kStone", 1, book(False, "p")), b.select(0), b.use(), b.select(1), b.use()))
    step("books: nothing is left of them", lambda: ([b.give(slot, None) for slot in range(9, 46)], b.select(0)))

    section[0] = "horn"
    step("horn: it is blown for seven seconds, and not again before they are over", {
        0: lambda: b.give(36, "kGoatHorn"), 2: b.use, 60: b.use}, ticks=160)
    step("horn: let go of early, it waits all the same", {0: b.use, 10: lambda: b.action(RELEASE_USE), 20: b.use, 145: b.use,
                                                          150: lambda: b.action(RELEASE_USE)}, ticks=300)
    step("horn: another instrument, in the off hand", {0: lambda: b.give(45, "kGoatHorn", 1, {"kInstrument": varint(8)}), 2: lambda: b.use(1),
                                                       10: lambda: b.select(1)}, ticks=160)
    step("horn: one that has none", {0: lambda: without(37, "kGoatHorn", "kInstrument"), 2: b.use}, ticks=12)
    step("horn: they are put away", lambda: (b.give(36, None), b.give(37, None), b.give(45, None), b.select(0)))

    section[0] = "spyglass"
    step("spyglass: raised, and lowered", {0: lambda: b.give(36, "kSpyglass"), 2: b.use, 12: lambda: b.action(RELEASE_USE)}, ticks=20)
    step("spyglass: raised, and another slot taken", {0: b.use, 10: lambda: b.select(1)}, ticks=16)
    step("spyglass: for all of its minute", {0: lambda: b.select(0), 2: b.use}, ticks=1215)
    step("spyglass: it is put away", lambda: b.give(36, None))

    section[0] = "compass"
    stone = above(ground(1, -2))
    step("compass: a lodestone", lambda: lock.console("setblock {} {} {} minecraft:lodestone".format(*stone)))
    step("compass: ...and compasses", lambda: (b.give(36, "kCompass", 3), b.give(37, "kCompass"), b.give(38, "kStick")))
    step("compass: bound by a creative player: another one is", lambda: b.use_on(stone))
    step("compass: on the block beside it nothing is", lambda: b.use_on(ground(1, -1)))
    step("compass: by a survivor with three of them, then with one", lambda: (survivor(True), lock.sync(), b.use_on(stone), b.select(1), b.use_on(stone)))
    step("compass: the same one again", lambda: b.use_on(stone))
    step("compass: B is creative again, and has others that point at what is no lodestone", lambda: (
        survivor(False), lock.sync(), b.give(20, "kCompass", 2, tracker(*ground(0, 0))), b.give(21, "kCompass", 1, tracker(*ground(0, 0), tracked=False)),
        b.give(22, "kCompass", 1, tracker(*ground(0, 0), dimension="minecraft:the_nether")), b.give(23, "kCompass", 1, tracker(stone[0], 400, stone[2])),
        b.give(24, "kCompass", 1, {"kLodestoneTracker": b"\x00\x01"}), b.give(25, "kStick", 1, tracker(*ground(0, 0)))))
    step("compass: the lodestone is taken away: all of its compasses are lost", lambda: lock.console("setblock {} {} {} minecraft:air".format(*stone)))
    step("compass: one that points where nobody is", lambda: b.give(26, "kCompass", 1, tracker(stone[0] + 4000, 64, stone[2] + 4000)), ticks=200)
    step("compass: they are put away", lambda: ([b.give(slot, None) for slot in range(9, 46)], b.select(0)))

    section[0] = "stick"
    stair, plain, post = above(ground(1, -2)), ground(1, -1), above(ground(2, -1))
    sneak = lambda on: b.c.send("player_input", bytes([0x20 if on else 0]))      # noqa: E731
    step("stick: a stair, a fence, and a stick for them", lambda: (
        lock.console("setblock {} {} {} minecraft:oak_stairs".format(*stair)), lock.console("setblock {} {} {} minecraft:oak_fence".format(*post)),
        lock.console("setblock {} {} {} minecraft:stone".format(*plain)), b.give(36, "kDebugStick"), b.select(0)))
    step("stick: of no operator nothing comes", lambda: (b.destroy(stair), b.use_on(stair)))
    step("stick: B is one", lambda: lock.console(f"op {name_b}"))
    step("stick: the right button, before anything was chosen: the first of its properties", lambda: b.use_on(stair))
    step("stick: again", lambda: b.use_on(stair))
    step("stick: with the sneak key, back", lambda: (sneak(True), b.use_on(stair), sneak(False)))
    step("stick: the left button: the first is chosen", lambda: b.destroy(stair))
    step("stick: the second", lambda: b.destroy(stair))
    step("stick: its next value, and the next, round the end", lambda: (b.use_on(stair), b.use_on(stair)))
    step("stick: back to the first, and round to the last", lambda: (sneak(True), b.destroy(stair), b.destroy(stair), sneak(False)))
    step("stick: of the fence the last is chosen first, with the sneak key", lambda: (sneak(True), b.destroy(post), sneak(False)))
    step("stick: the fence joins nothing that is there", lambda: (b.use_on(post), b.destroy(post), b.use_on(post)))
    step("stick: the stair's is remembered", lambda: b.use_on(stair))
    step("stick: a stone has none", lambda: (b.destroy(plain), b.use_on(plain)))
    step("stick: one with no state of its own", lambda: (without(36, "kDebugStick", "kDebugStickState"), b.destroy(stair), b.use_on(stair)))
    step("stick: a survivor's does nothing", lambda: (b.give(36, "kDebugStick"), survivor(True), lock.sync(), b.start_destroy(stair), b.abort_destroy(stair),
                                                      b.use_on(stair)))
    step("stick: all is as it was", lambda: (
        survivor(False), lock.console(f"deop {name_b}"), [lock.console("setblock {} {} {} minecraft:air".format(*p)) for p in (stair, post)],
        lock.console("setblock {} {} {} minecraft:grass_block".format(*plain)), b.give(36, None)))
    # ---- a map used on banners (MapItem.useOn): what is marked on it, told to who carries it. A mark that is due waits for the fifth
    # tick, and a banner that is gone for the column of the map it is in: sixteen.
    section[0] = "map"
    flag, side = above(ground(1, -2)), above(ground(2, -2))
    lay = lambda what, at: lock.console("setblock {} {} {} {}".format(*at, what))        # noqa: E731
    map_of: list = []

    def makes_map():
        b.give(36, "kMap")
        b.select(0)
        b.use()

    def takes_map():
        told = [mc.Reader(bytes.fromhex(h)).varint() for name, h in b.log if name == "map_item_data"]
        map_of.append(told[-1])
        b.give(36, "kFilledMap", 1, {"kMapId": varint(told[-1])})
        b.give(37, None)
    step("map: B makes one", makes_map, ticks=20)
    if not only or "map" in only:
        step("map: ...and holds it", takes_map, ticks=20)
    step("map: a banner with a name", lambda: lay('minecraft:red_banner[rotation=3]{CustomName:{text:"Home",color:"gold"}}', flag))
    step("map: used on it", lambda: b.use_on(flag), ticks=20)
    step("map: used on it again", lambda: b.use_on(flag), ticks=20)
    step("map: on two of them, one on a wall, and on the ground", lambda: (
        lay("minecraft:stone", above(ground(3, -2))), lay("minecraft:light_gray_wall_banner[facing=west]", side), lock.sync(),
        b.use_on(flag), b.use_on(side), b.use_on(ground(0, -1))), ticks=20)
    step("map: the one has another name now", lambda: lay('minecraft:red_banner[rotation=3]{CustomName:"Away"}', flag), ticks=24)
    step("map: used on it", lambda: b.use_on(flag), ticks=20)
    step("map: put away", lambda: b.select(3))
    step("map: ...and the banners are gone", lambda: (lay("minecraft:air", flag), lay("minecraft:air", side)), ticks=24)
    step("map: held", lambda: b.select(0), ticks=24)
    step("map: another banner", lambda: lay("minecraft:white_banner", flag))
    step("map: a stack that names none", lambda: (b.give(38, "kFilledMap"), b.select(2)))
    step("map: ...used on it", lambda: b.use_on(flag))
    step("map: held again, and used on it", {0: lambda: b.select(0), 3: lambda: b.use_on(flag)}, ticks=20)
    step("map: another colour, and used on it", {0: lambda: lay("minecraft:black_banner", flag), 4: lambda: b.use_on(flag)}, ticks=24)
    step("map: it is put away", lambda: (b.give(36, None), b.give(38, None), b.select(0)))
    step("map: ...and all of it is gone", lambda: [lay("minecraft:air", at) for at in (flag, side, above(ground(3, -2)))])
    section[0] = "setup"
    step("B disconnects", lambda: b.c.close(), ticks=10, b_alive=False)

    lock.close()
    with open(out_path, "w") as f:
        json.dump({"ids": {"A": a.entity_id, "B": b.entity_id}, "at": {"A": a.pos, "B": b.pos}, "steps": steps}, f, indent=1)
    a.c.close()
    print(f"wrote {out_path}: A is entity {a.entity_id}, B is {b.entity_id}")


# ----------------------------------------------------------------------------- diff

SOURCE_BLOCKS, SOURCE_NEUTRAL, SOURCE_PLAYERS = 4, 6, 7   # SoundSource ordinals
# What eating sounds like: a bite is loud or half as loud and of a pitch about one, a gulp and a
# burp nearly one - each drawn anew (Consumable.emitParticlesAndSounds, FoodProperties.onConsume).
TELEPORTED = mc.SOUND["kItemChorusFruitTeleport"]
# entity::kShown: the attributes a client reads of an entity it merely sees.
SHOWN = {mc.ATTRIBUTE[k] for k in ("kScale", "kNameTagDistance", "kBelowNameDistance", "kMaxHealth", "kBlockInteractionRange")}
EATING = {mc.SOUND[k]: k for k in ("kEntityGenericEat", "kEntityGenericDrink", "kEntityPlayerBurp", "kItemHoneyBottleDrink")}


EFFECT_NAMES = {v: k[1:] for k, v in mc.EFFECT.items() if k not in ("kCount", "kColouredParticle", "kAmbientAlpha")}


def _sound_names() -> dict:
    """Sound events by id, from the jar's report: what the rows of a hit name their sounds by."""
    report = sorted((Path(__file__).resolve().parents[2] / ".cache" / "mc").glob("*/reports/registries.json"))
    if not report:
        sys.exit("swing_probe: reports/registries.json is missing (mcgen.py reports)")
    entries = json.loads(report[-1].read_text())["minecraft:sound_event"]["entries"]
    return {e["protocol_id"]: n.split(":", 1)[1] for n, e in entries.items()}


def _stack(stack):
    """A stack with its components in one order: a vanilla server keeps them in the order they came,
    ours by type (docs/architecture.md, "Items")."""
    # (...and the enchantments of one in the order of a map of its own, which is another every run.)
    return None if stack is None else (stack[0], stack[1], sorted(
        ((k, sorted(v.items()) if isinstance(v, dict) else v) for k, v in stack[2].items()), key=str))


def _normalise(rec: dict, who: str) -> dict[str, list]:
    ids = {rec["ids"]["A"]: "A", rec["ids"]["B"]: "B"}
    item_type = mc.ENTITY_TYPE["kItem"]
    items = pigs = 0
    wearing = {}    # what an entity was last said to hold and wear, as its row
    bx, _, bz = rec["at"]["B"]
    ax, _, az = rec["at"]["A"]
    sounds = _sound_names()

    def near(pos: tuple) -> bool:
        return abs(pos[0] + 0.5 - bx) <= 4 and abs(pos[2] + 0.5 - bz) <= 4

    out = {}
    for st in rec["steps"]:
        rows = []
        hits = st.get("part") == "hit"
        used = st.get("part") in USED
        ends, swung = st.get("ends", {}).get(who), {}
        for index, (name, h) in enumerate(st.get(who, [])):
            r = mc.Reader(bytes.fromhex(h))
            if hits and name == "level_event":
                kind = r.i32()
                pos = mc.unpack_block_pos(r.u64())
                if near(pos):
                    rows.append((name, f"{kind} data {r.i32()}"))
                continue
            if name in ("update_mob_effect", "remove_mob_effect"):
                # An effect its own client is told of: which, how strong, for how long, how it is shown (8: it
                # is new). Effects that go together go in the order of a map of the JVM's: sorted.
                eid, effect = r.varint(), EFFECT_NAMES[r.varint()]
                row = (name, f"{ids.get(eid, eid)} {effect}" + ("" if name[0] == "r" else f" {r.varint()} for {r.svarint()} flags {r.u8()}"))
                at = len(rows)
                while name[0] == "r" and at > 0 and rows[at - 1][0] == name and rows[at - 1][1] > row[1]:
                    at -= 1
                rows.insert(at, row)
                continue
            if hits and name in ("sound", "set_entity_data", "damage_event", "add_entity", "remove_entities",
                                 "take_item_entity") + tuple(OF_HITS):
                # ---- the steps of a hit: who was hurt by whom, what it sounded like, what was thrown how
                # hard, whose health is what. A sound is named; how loud and how high a hit's own are is
                # compared, a cry's is its maker's draw. What makes a noise by itself (a pig has its wits:
                # it grunts on a vanilla server) and what is far from the three of them is left out.
                if name == "sound":
                    holder, source = r.varint(), r.varint()
                    x, z = r.i32() / 8.0, (r.i32(), r.i32())[1] / 8.0
                    event = sounds.get(holder - 1, str(holder - 1))
                    # (Of the pigs, the two players and what they hold: a world that hurts has other things in
                    # it - a slime hops by on a vanilla server.)
                    mine = event.startswith(("entity.pig.", "entity.spider.", "entity.player.", "entity.generic.", "entity.wind_charge.", "item.",
                                             "enchant."))
                    if not mine or event.endswith((".ambient", ".step")) or not (
                            (abs(x - bx) <= 4 and abs(z - bz) <= 4) or (abs(x - ax) <= 1 and abs(z - az) <= 1)):
                        continue
                    if event.startswith("item.shield."):       # (at a pitch the server draws)
                        rows.append((name, f"{event} source {source} volume {r.f32():g}"))
                    elif event.startswith(("entity.player.attack.", "item.")):
                        rows.append((name, f"{event} source {source} volume {r.f32():g} pitch {r.f32():g}"))
                    else:
                        rows.append((name, f"{event} source {source}"))
                elif name == "add_entity":
                    eid = r.varint()
                    r.take(16)
                    kind = r.varint()
                    x, z = r.f64(), (r.f64(), r.f64())[1]
                    if kind == mc.ENTITY_TYPE["kPig"] and abs(x - bx) <= 4 and abs(z - bz) <= 4 and eid not in ids:
                        pigs += 1
                        ids[eid] = f"pig{pigs}"
                        rows.append((name, ids[eid]))
                    elif kind == mc.ENTITY_TYPE["kSpider"] and abs(x - bx) <= 4 and abs(z - bz) <= 4 and eid not in ids:
                        ids[eid] = "the spider"     # (no pig: how it is thrown is not compared - it has no wits to be thrown by)
                        rows.append((name, ids[eid]))
                elif name == "remove_entities":   # (ids come round again: what is gone is nobody)
                    for eid in [r.varint() for _ in range(r.varint())]:
                        ids.pop(eid, None)
                elif name == "damage_event":
                    eid, kind, cause, direct = r.varint(), r.varint(), r.varint() - 1, r.varint() - 1
                    if eid in ids:
                        rows.append((name, f"{ids[eid]} type {kind} by {ids.get(cause, cause)} with {ids.get(direct, direct)}"
                                     + (" from a place" if r.bool() else "")))
                elif name == "set_entity_data":
                    eid = r.varint()
                    if eid in ids and not ids[eid].startswith("item"):
                        data = mc.read_entity_data(r)
        # (A mob as it appears: vanilla says how healthy it is, ours where that is not its kind's.)
                        told = [f"{label} {data[mc.DATA[key]][1]:g}" for label, key in (
                            ("flags", "kSharedFlags"), ("uses", "kLivingEntityFlags"), ("health", "kHealth"))
                            if mc.DATA[key] in data and not (label == "health" and st.get("chance") and ids[eid] in ("A", "B"))
                            and not (label == "health" and st["step"].startswith("the console stands a spider"))]
                        if mc.DATA["kEffectParticles"] in data:     # what its effects show: a colour each
                            told.append("effects shown " + " ".join(sorted(f"{argb:08x}" for _, argb in data[mc.DATA["kEffectParticles"]][1])))
                        if told:
                            rows.append((name, f"{ids[eid]} {', '.join(told)}"))
                elif name == "set_health":
                    if not st.get("chance"):
                        rows.append((name, f"health {r.f32():g} food {r.varint()}"))
                elif name == "set_entity_motion":
                    eid = r.varint()
                    # (An item that lies about from the steps before is none of a hit's business.)
                    # While the game runs a pig moves as it pleases - on a vanilla server it has its wits, and
                    # hops now and then.
                    if eid in ids and (ids[eid] in ("A", "B") or (ids[eid].startswith("pig") and not st.get("runs"))):
                        rows.append((name, f"{ids[eid]} " + " ".join(f"{v:.4f}" for v in mc.read_lp_vec3(r))))
                elif name == "explode":
                    # ClientboundExplodePacket: the centre, the radius, how many blocks the rays reached (each
                    # ray's strength is a draw: left out), the particle, the sound.
                    e = mc.read_explosion(r)
                    rows.append((name, f"at {e['center'][0] - bx:.3f} {e['center'][2] - bz:.3f} radius {e['radius']:g}; particle {e['particle']}, "
                                 f"{sounds.get(e['sound'], e['sound'])}, {len(e['block_particles'])} block particles"))
                elif name == "add_entity_motion":       # ...and whom it throws how
                    rows.append((name, f"{ids.get(r.varint(), 'itself')} " + " ".join(f"{v:.3f}" for v in mc.read_lp_vec3(r))))
                elif name == "level_particles":
                    particle = r.varint()
                    if particle == mc.PARTICLE["kBlock"]:       # (BlockParticleOption: the dust of a landing behind a smash)
                        particle = f"block {r.varint()}"
                    r.bool(), r.bool()
                    at = (r.f64() - bx, r.f64(), r.f64() - bz)
                    spread = (r.f32(), r.f32(), r.f32(), r.f32(), r.f32(), r.f32())
                    rows.append((name, f"{particle} at {at[0]:.3f} {at[2]:.3f} by " + " ".join(f"{v:g}" for v in spread)
                                 + f" count {r.varint()}"))
                elif name == "update_attributes":
                    eid = r.varint()
                    if eid in ids:
                        told = []
                        for _ in range(r.varint()):
                            attribute, base = r.varint(), r.f64()
                            modifiers = sorted((r.str(), r.f64(), r.varint()) for _ in range(r.varint()))
                            # Of an entity it merely sees a client is told what a client reads of one (ours), or
                            # everything (vanilla): docs/architecture.md, "Attributes".
                            if ids[eid] == who or attribute in SHOWN:
                                told.append(f"{attribute}: {base:g}" + "".join(f" {m[0].split(':', 1)[1]} {m[1]:g}/{m[2]}" for m in modifiers))
                        # (A row an attribute: which of them share a packet is the order two things changed in a tick.)
                        rows.extend((name, f"{ids[eid]} {one}") for one in told)
                continue
            if name == "set_health" and st.get("told"):
                # (Between a cooldown and its end alone: how many come after hangs on how long the step was. And how much
                # it is hangs on how tired B was.)
                waits = [text for of, text in rows if of == "cooldown"]
                if waits and not waits[-1].endswith(" for 0"):
                    rows.append((name, "while it waits"))
                continue
            if name in OF_HITS:
                continue
            if used and name in ("open_book", "system_chat", "sound_entity", "container_set_slot", "map_item_data"):
                if name == "open_book":
                    rows.append((name, f"hand {r.varint()}"))
                elif name == "map_item_data":   # (its number and its colours are each server's own: the marks, if any are told)
                    r.varint(), r.i8(), r.bool()
                    if r.bool():
                        marks = [(r.varint(), r.i8(), r.i8(), r.i8(), r.nbt() if r.bool() else None) for _ in range(r.varint())]
                        rows.append((name, " ".join(f"{m[0]} at {m[1]},{m[2]} turned {m[3]} named {m[4]};" for m in sorted(marks, key=str))))
                elif name == "system_chat":     # (what an operator is told of others' commands is chat: over the hotbar alone)
                    said = r.nbt()
                    if r.bool():
                        rows.append((name, f"{json.dumps(said, sort_keys=True, default=str)}"))
                elif name == "sound_entity":
                    event, source, eid = sounds.get(r.varint() - 1), r.varint(), r.varint()
                    rows.append((name, f"{event} source {source} of {ids.get(eid, eid)} volume {r.f32():g} pitch {r.f32():g}"))
                else:
                    r.varint(), r.varint()
                    slot, stack = r.i16(), mc.read_item(r)
                    rows.append((name, f"slot {slot}: {_stack(stack)} {sorted(stack[2].items()) if stack else ''}"))
                continue
            if name in OF_USED:
                continue
            if name == "sound":
                holder, source = r.varint(), r.varint()
                r.take(12)
                if holder - 1 in EATING:
                    volume, pitch = r.f32(), r.f32()
                    assert volume in (0.5, 1.0) and 0.6 <= pitch <= 1.4, (volume, pitch)
                    row = (name, f"{EATING[holder - 1]} source {source}")
                    # (A meal that is broken off: how many munches there were by then hangs on how soon the client was heard.)
                    if not (st.get("broken") and rows and rows[-1] == row):
                        rows.append(row)
                elif source in (SOURCE_BLOCKS, SOURCE_PLAYERS):
                    rows.append((name, f"event {holder - 1} source {source} volume {r.f32():g} pitch {r.f32():g}"))
            elif name == "block_update":
                pos = mc.unpack_block_pos(r.u64())
                # (A hit changes no block: what is sent here is the blocks under a player whose client stands where the
                # server's own body of it does not - one that hits from the air -, every two hundred ticks at most.)
                if near(pos) and not hits:
                    rows.append((name, f"state {r.varint()}"))
            elif name == "level_event":
                kind = r.i32()
                pos = mc.unpack_block_pos(r.u64())
                if kind == 2017:            # the trail of a random teleport: where to is the server's draw
                    rows.append((name, "2017, from where B stood" if near(pos) else "2017, from elsewhere"))
                    continue
                if not near(pos):
                    continue
                if kind in MINING_EVENTS:    # one a tick of mining, and how many ticks is the bot's pace
                    row = (name, f"mining, face {r.i32()}")
                    if not rows or rows[-1] != row:
                        rows.append(row)
                else:
                    rows.append((name, f"{kind} data {r.i32()}"))
            elif name == "block_destruction":
                eid = r.varint()
                pos = mc.unpack_block_pos(r.u64())
                stage = r.u8()
                if near(pos):
                    shown = "stage %d" % stage if stage < 10 else "none" if stage == 255 else "over"
                    rows.append((name, f"{ids.get(eid, eid)} {shown}"))
            elif name in OF_MINING and st.get("section") != "mine" and not hits:
                continue    # (what the steps of the arm were never held to: see OF_MINING)
            elif name == "cooldown":
                rows.append((name, f"{r.str()} for {r.varint()}"))
            elif name == "player_position":     # (where a fruit takes it is drawn: which parts are offsets to its client is not)
                r.take(r.remaining() - 4)
                # (...and one that is taken further than ten blocks, one in thirty-five, is told a second time, with none: its
                # answer is held against where the tick began in which it ate - "moved too quickly!".)
                if flags := r.i32():
                    rows.append((name, f"relative {flags:#x}"))
            elif name == "block_changed_ack":
                rows.append((name, str(r.varint())))
            elif name == "container_set_slot":
                r.varint(), r.varint()
                rows.append((name, f"slot {r.i16()}: {_stack(mc.read_item(r))}"))
            elif name == "set_equipment":    # the entity, then (slot, stack) until a slot without the high bit
                eid = r.varint()
                if eid in ids:
                    worn = []
                    while True:
                        slot = r.u8()
                        worn.append(f"{slot & 0x7F}: {_stack(mc.read_item(r))}")
                        if not slot & 0x80:
                            break
                    row = (name, f"{ids[eid]} {', '.join(worn)}")
                    # (A vanilla server shows what a mob wears as the mob appears, and again with its first tick.)
                    if not (st.get("runs") and wearing.get(ids[eid]) == row):
                        rows.append(row)
                    wearing[ids[eid]] = row
            elif name == "set_entity_data":
                eid = r.varint()
                if ids.get(eid, "").startswith("item"):
                    stack = mc.read_entity_data(r).get(mc.ITEM_DATA["kItem"])
                    if stack is not None:
                        rows.append((name, f"{ids[eid]} is {stack}"))
                elif eid in ids:    # LivingEntity's flags: 1 using an item, 2 with the off hand
                    using = mc.read_entity_data(r).get(mc.DATA["kLivingEntityFlags"])
                    if using is not None:
                        rows.append((name, f"{ids[eid]} uses: {using[1]}"))
            elif name == "entity_event":
                eid = r.i32()
                if eid in ids:
                    rows.append((name, f"{ids[eid]} {r.u8()}"))
            elif name == "add_entity":
                eid = r.varint()
                r.take(16)
                if r.varint() == item_type and eid not in ids:
                    items += 1
                    ids[eid] = f"item{items}"
                    rows.append((name, ids[eid]))
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if ids.get(eid, "").startswith("item"):
                        rows.append((name, ids.pop(eid)))
            elif name == "take_item_entity":
                eid, collector = r.varint(), r.varint()
                if eid in ids:
                    rows.append((name, f"{ids[eid]} -> {ids.get(collector, collector)}"))
            elif name in ARM:
                eid = r.varint()
                if eid in ids:
                    row = (name, f"{ids[eid]} {r.d[r.i:].hex()}")
                    # A swing that is begun again in the tick it began in, by the same hand in the same way, is no
                    # other to a client (SwingState.start: "ticks = 0", which it is). A vanilla server tells of it
                    # every time - two punches, a drop and a punch, a click on a block, of which handleUseItemOn has
                    # the branch twice -, ours once: one row.
                    if name == "swing_animation" and ends is not None:
                        told = (bisect.bisect_right(ends, index), row)     # (in which tick, and what)
                        if swung.get(eid) == told:
                            continue
                        swung[eid] = told
                    rows.append(row)
            elif name == "section_blocks_update":
                # The blocks of one section that changed in a tick, in the order of a hash set of the server's
                # (ChunkHolder's ShortOpenHashSet): sorted - both halves of a door go in one tick.
                section = r.take(8).hex()
                rows.append((name, f"{section} " + " ".join(f"{v:x}" for v in sorted(r.varlong() for _ in range(r.varint())))))
            elif name in ("disconnect", "set_action_bar_text", "sound_entity"):
                rows.append((name, h[:40]))
        if hits:
            # What the tracker tells - whose velocity, health, flags, attributes and hands are what - comes
            # entity by entity in an order that is each server's own, and once or twice: compared as a set,
            # after what happened.
            shown = ("set_entity_motion", "set_entity_data", "update_attributes", "set_equipment", "set_health")
            rows = [row for row in rows if row[0] not in shown] + sorted({row for row in rows if row[0] in shown})
        if st.get("section") == "mine":
            # A vanilla server shows a new entity to who is near the moment it is made, ours when
            # its tracker next looks: the same tick, another place among that tick's packets. So
            # what a step of mining tells of items is compared by itself, after the rest.
            of_items = [row for row in rows if row[0] in ITEMS or row[0] == "set_entity_data"]
            rows = [row for row in rows if row not in of_items] + of_items
        if used:
            # What an entity sounds like goes out once the tracker has shown it, here (Game::send_entity_sounds), and on a vanilla
            # server where it is made: behind the rest of its step.
            rows.sort(key=lambda row: row[0] == "sound_entity")
            # Which column of a map is looked at in a tick is the count of its holder's looks, and a loop more or less between two
            # steps moves that: what a step leaves on the map is compared, and not on the way to what.
            told = [i for i, row in enumerate(rows) if row[0] == "map_item_data"]
            rows = [row for i, row in enumerate(rows) if row[0] != "map_item_data" or i == told[-1]]
        out[st["step"]] = rows
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    for who in ("A", "B"):
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        left, right = _normalise(ref, who), _normalise(ours, who)
        for step in left:
            x, y = left[step], right.get(step, [])
            print(f"== {step}: {'same' if x == y else 'DIFFERENT'} ({len(x)} / {len(y)} packets)")
            if x == y:
                continue
            different += 1
            for i in range(max(len(x), len(y))):
                lhs = x[i] if i < len(x) else ("", "")
                rhs = y[i] if i < len(y) else ("", "")
                wide = 52 if "-v" not in sys.argv else 200
                print(f"   {lhs[0]:19s}{lhs[1][:wide]:{wide}s} {' ' if lhs == rhs else '|'} {rhs[0]:19s}{rhs[1][:wide]}")
    print(f"{different} steps differ")
    return different


def main() -> int:
    if len(sys.argv) >= 4 and sys.argv[1] == "record":
        if len(sys.argv) < 7:
            raise SystemExit("record <port> <out.json> <name A> <name B> <console>: the console keeps the servers in step - compare.py has one")
        only = {w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[len("--only="):].split(",") if w}
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], only)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":    # (compare.py says --only= here too: the steps are the recording's)
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
