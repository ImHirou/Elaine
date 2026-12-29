# SPDX-License-Identifier: GPL-3.0-or-later
"""The body of a vanilla client: how a LocalPlayer goes by its keys, and what it says of that.

The test client (mcproto.py) says that it is wherever a scenario wants it. A scenario or a probe that is about whether a server
believes its client needs one that goes as a client goes: this is that, written from the 26.3 client jar and sharing nothing with
the server's physics - LivingEntity.aiStep and travelInAir, Entity.move with its collision and its step up, Player's edge while it
sneaks, what a web, powder snow and a bush hold, a ladder, slime and honey, LocalPlayer.sendPosition. Water, wings and vehicles are
not in it.

The shapes of the blocks are the jar's, out of the generated tables (as mcproto's ids are); which block stands where is what the
client was told (`Client.block_at`), or whatever function is given.

Floats are floats: what the class has as a float is rounded to one at every step, or its places would be off in the last digits
and a server that compares them would not be tested by them.
"""
from __future__ import annotations

import math
import re
import struct

import mcproto as mc

EPS = 1.0e-7


def f32(v: float) -> float:
    return struct.unpack("f", struct.pack("f", v))[0]


SIN = [f32(math.sin(i / 10430.378350470453)) for i in range(65536)]     # Mth.SIN
SIN[0], SIN[16384], SIN[32768], SIN[49152] = 0.0, 1.0, 0.0, -1.0


def sin(v: float) -> float:
    return SIN[math.trunc(v * 10430.378350470453 + 0.5) & 65535] if v >= 0 else -SIN[math.trunc(-v * 10430.378350470453 + 0.5) & 65535]


def cos(v: float) -> float:
    return SIN[math.trunc(abs(v) * 10430.378350470453 + 16384.0 + 0.5) & 65535]


# ----------------------------------------------------------------------------- shapes

class _Tables:
    """What the generated tables say of a state: its collision shape, and what it is to who is on it or in it."""

    def __init__(self):
        text = "".join((mc._gen_dir() / name).read_text() for name in ("physics.hpp", "live_tables.inc"))  # (kMaterials: a pack may change it)
        self.collision = (mc._gen_dir() / "state_collision.bin").read_bytes()
        self.state = (mc._gen_dir() / "state_physics.bin").read_bytes()
        self.tagged = (mc._gen_dir() / "state_physics_tags.bin").read_bytes()     # (as the jar's tags have it)

        def numbers(name: str) -> str:
            return re.search(name + r"\[\w*\] = \{(.*?)\n?\};", text, re.S).group(1)
        coords = [float(v) for v in re.findall(r"-?\d+\.\d+(?:e-?\d+)?", numbers("kShapeCoords"))]
        cells = [int(v, 16) for v in re.findall(r"0x([0-9A-Fa-f]+)ull", numbers("kShapeCells"))]
        self.shapes = []
        for at, first, nx, ny, nz in (map(int, m) for m in re.findall(r"\{(\d+), (\d+), (\d+), (\d+), (\d+)\}", numbers("kShapes"))):
            xs, ys, zs = coords[at:at + nx + 1], coords[at + nx + 1:at + nx + ny + 2], coords[at + nx + ny + 2:at + nx + ny + nz + 3]
            full = [(x, y, z) for x in range(nx) for y in range(ny) for z in range(nz)
                    if cells[first + ((x * ny + y) * nz + z >> 6)] >> (((x * ny + y) * nz + z) & 63) & 1] if nx else []
            self.shapes.append((ys if full else [], [(xs[x], ys[y], zs[z], xs[x + 1], ys[y + 1], zs[z + 1]) for x, y, z in full]))
        self.materials = [(float(a), float(b), float(c), float(d), int(flags, 16), inside) for a, b, c, d, flags, inside in
                          re.findall(r"\{([\d.]+)f, ([\d.]+)f, ([\d.]+)f, ([\d.]+)f, 0x([0-9A-Fa-f]+), (kInside\w+),", numbers("kMaterials"))]
        boxes = [tuple(float(v) for v in row.split(",")) for row in
                 re.findall(r"\{([^{}]+)\}", re.search(r"kMovedBoxes\[\d+\]\[6\] = \{(.*?)\};", text).group(1))]
        states, of = ([int(v) for v in re.search(name + r"\[\d+\] = \{(.*?)\};", text).group(1).split(",")] for name in ("kMovedStates", "kMovedBoxOf"))
        self.moved = {state: boxes[box] for state, box in zip(states, of)}      # x0 x1 y0 y1 z0 z1
        self.cube = next(i for i, (_, boxes) in enumerate(self.shapes) if boxes == [(0.0, 0.0, 0.0, 1.0, 1.0, 1.0)])

    def material(self, state: int) -> tuple:
        """friction, speed factor, jump factor, bounce, flags, kInside* - of the flags what no tag says: those are tags_of's"""
        return self.materials[self.state[state] >> 3]

    def tags_of(self, state: int) -> int:
        """What the tags of its block say: FENCE, WALL_OR_GATE, CLIMBABLE."""
        return self.tagged[state]

    def is_cube(self, state: int) -> bool:
        return int.from_bytes(self.collision[2 * state:2 * state + 2], "little") == self.cube

    def shape(self, state: int, x: int, z: int) -> tuple | None:
        """Its y coordinates and its boxes; None: nothing stands there."""
        number = int.from_bytes(self.collision[2 * state:2 * state + 2], "little")
        if number == 0xFFFF:        # bamboo, a speleothem: BlockState.getOffset, by where it stands (Mth.getSeed(x, 0, z))
            b = self.moved[state]
            wraps = lambda v, bits: (v + (1 << bits - 1)) % (1 << bits) - (1 << bits - 1)       # noqa: E731
            seed = wraps(x * 3129871, 32) ^ wraps(z * 116129781, 64)
            seed = wraps(seed * seed * 42317861 + seed * 11, 64) >> 16
            most = 0.25 if b[1] - b[0] < 0.2 else 0.125
            dx, dz = (max(-most, min((f32((seed >> at & 15) / 15.0) - 0.5) * 0.5, most)) for at in (0, 8))
            return [b[2], b[3]], [(b[0] + dx, b[2], b[4] + dz, b[1] + dx, b[3], b[5] + dz)]
        return self.shapes[number] if self.shapes[number][1] else None


TABLES = _Tables()
WALL_OR_GATE, FENCE, CLIMBABLE = 0x2, 0x1, 0x8    # of _Tables.tags_of
ASKED_SHAPE, STEP_SLIME = 0x200, 0x20              # of a material's flags


def moved(box: tuple, x: float, y: float, z: float) -> tuple:
    return (box[0] + x, box[1] + y, box[2] + z, box[3] + x, box[4] + y, box[5] + z)


def towards(box: tuple, x: float, y: float, z: float) -> tuple:
    """AABB.expandTowards"""
    return (box[0] + min(x, 0.0), box[1] + min(y, 0.0), box[2] + min(z, 0.0), box[3] + max(x, 0.0), box[4] + max(y, 0.0), box[5] + max(z, 0.0))


def meet(a: tuple, b: tuple, by: float = 0.0) -> bool:
    """Do they overlap, by more than `by` every way?"""
    return all(a[i] + by < b[i + 3] and b[i] + by < a[i + 3] for i in range(3))


class Blocks:
    """What stands about a client: `asks(pos)` is the state there (None: no chunk) - asked once a tick at the most."""

    def __init__(self, asks):
        self.asks = asks
        self.known: dict = {}
        self.walls: list[tuple] = []        # the boxes of who is a wall himself: a boat, a shulker
        self.water: tuple = ()              # the states that are a source of water (all the water that a body knows)

    def block(self, pos: tuple) -> int | None:
        state = self.known.get(pos, -1)
        if state == -1:
            state = self.known[pos] = self.asks(pos)
        return state

    def shapes(self, box: tuple, who: "Body | None" = None) -> list:
        """BlockCollisions: (its y coordinates, its boxes) of every shape that `box` meets, where they stand."""
        out = [([w[1], w[4]], [w]) for w in self.walls if meet(w, box)]
        for z in range(math.floor(box[2] - EPS) - 1, math.floor(box[5] + EPS) + 2):
            for y in range(math.floor(box[1] - EPS) - 1, math.floor(box[4] + EPS) + 2):
                for x in range(math.floor(box[0] - EPS) - 1, math.floor(box[3] + EPS) + 2):
                    state = self.block((x, y, z))
                    if not state:
                        continue
                    shape = self.shape_of(state, (x, y, z), who)
                    if shape is None:
                        continue
                    boxes = [moved(b, x, y, z) for b in shape[1]]
                    if any(meet(b, box, EPS) for b in boxes):
                        out.append(([v + y for v in shape[0]], boxes))
        return out

    def shape_of(self, state: int, at: tuple, who: "Body | None") -> tuple | None:
        x, y, z = at
        _, _, _, _, flags, inside = TABLES.material(state)
        if inside == "kInsidePowderSnow":   # PowderSnowBlock.getCollisionShape
            if who is None:
                return None
            if who.fell > 2.5:
                return [0.0, 0.8999999761581421], [(0.0, 0.0, 0.0, 1.0, 0.8999999761581421, 1.0)]
            above = who.pos[1] > y + 1.0 - 9.999999747378752e-06
            return TABLES.shapes[TABLES.cube] if who.leather_boots and above and not who.sneaks else None
        if flags & ASKED_SHAPE and who is not None:     # ScaffoldingBlock's
            if who.sneaks or not who.pos[1] > y + 1.0 - 9.999999747378752e-06:
                return None                 # (but for the floor of a piece that hangs, which nobody here stands on)
        return TABLES.shape(state, x, z)


def slide(shapes: list, box: tuple, axis: int, d: float) -> float:
    """Shapes.collide: how much of `d` along an axis they leave to the box."""
    b, c = (axis + 1) % 3, (axis + 2) % 3
    for _, boxes in shapes:
        if abs(d) < EPS:
            return 0.0
        for s in boxes:
            if not (box[b] + EPS < s[b + 3] and box[b + 3] - EPS > s[b] and box[c] + EPS < s[c + 3] and box[c + 3] - EPS > s[c]):
                continue
            if d > 0 and box[axis + 3] - EPS < s[axis]:
                d = min(d, max(s[axis] - box[axis + 3], -EPS))
            elif d < 0 and box[axis] + EPS > s[axis + 3]:
                d = max(d, min(s[axis + 3] - box[axis], EPS))
    return d


def stopped(shapes: list, box: tuple, way: tuple) -> tuple:
    """Entity.collideWithShapes: y first, then the longer of the other two."""
    if not shapes:
        return tuple(way)
    got = [0.0, 0.0, 0.0]
    for axis in (1, 2, 0) if abs(way[0]) < abs(way[2]) else (1, 0, 2):
        if way[axis] != 0:
            got[axis] = slide(shapes, moved(box, *got), axis, way[axis])
    return tuple(got)


# ----------------------------------------------------------------------------- the client's body

# Avatar.POSES, of who is on foot: how high it is, and where its eyes are.
STANDS, CROUCHES, LIES = ((f32(tall), f32(eyes)) for tall, eyes in ((1.8, 1.62), (1.5, 1.27), (0.6, 0.4)))


class Body:
    """`wide`, `step`: a player's (EntityTypes.PLAYER, the attribute step_height) - or those of what it steers, which goes by the
    same rules, and is as `tall` as it is: a player is by its pose."""

    def __init__(self, blocks: Blocks, pos: tuple, wide: float = 0.6, tall: float | None = None, step: float = 0.6):
        self.blocks = blocks
        self.half, self.step = f32(f32(wide) / 2.0), f32(step)
        self.poses = tall is None
        self.pose = STANDS if tall is None else (f32(tall), f32(f32(tall) * f32(0.85)))
        self.swims = self.eyes_in_water = False         # Entity.isSwimming, isEyeInFluid
        self.pos = [float(v) for v in pos]
        self.vel = [0.0, 0.0, 0.0]
        self.yaw = 0.0
        self.on_ground = False
        self.fell = 0.0                 # Entity.fallDistance, as far as powder snow asks
        self.stuck = None               # stuckSpeedMultiplier
        self.beside = self.said_beside = False      # horizontalCollision, and as it was last said
        self.under = None               # mainSupportingBlockPos
        self.delay = 0                  # noJumpDelay
        self.in_snow = self.was_in_snow = False
        self.leather_boots = False
        self.speed = 0.10000000149011612                # the attribute movement_speed, without the sprint's
        # the keys
        self.forward = self.left = 0
        self.jumps = self.sneaks = self.sprints = False
        # LocalPlayer.xLast ..., positionReminder
        self.said = tuple(self.pos)
        self.said_ground = False
        self.reminder = 0

    @property
    def height(self) -> float:
        return self.pose[0]

    def _has_room(self, pose: tuple) -> bool:
        """Player.canPlayerFitWithinBlocksAndEntitiesWhen"""
        x, y, z = self.pos
        w = self.half
        return not self.blocks.shapes((x - w + EPS, y + EPS, z - w + EPS, x + w - EPS, y + pose[0] - EPS, z + w - EPS), self)

    def take_pose(self) -> None:
        """Player.updatePlayerPose, the last thing of its tick: what it would be in, or crouching if that has no room, or lying."""
        if not self.poses:
            return
        wants = LIES if self.swims else CROUCHES if self.sneaks else STANDS
        if self._has_room(wants):       # (and so for the lower ones)
            self.pose = wants
        elif self._has_room(LIES):
            self.pose = CROUCHES if self._has_room(CROUCHES) else LIES

    def water(self) -> tuple[float, bool]:
        """EntityFluidInteraction.update: how deep it is in water that stands, and whether its eyes are."""
        x, y, z = self.pos
        w = self.half - 0.001
        deep, eyes = 0.0, y + self.pose[1]
        for by in range(math.floor(y + 0.001), math.ceil(y + self.height - 0.001)):
            for bx in range(math.floor(x - w), math.ceil(x + w)):
                for bz in range(math.floor(z - w), math.ceil(z + w)):
                    if not self._is_water(bx, by, bz):
                        continue
                    top = by + (1.0 if self._is_water(bx, by + 1, bz) else f32(8.0 / 9.0))
                    if top >= y + 0.001:
                        deep = max(deep, top - y)
        x, by, z = math.floor(x), math.floor(eyes), math.floor(z)
        above = self.blocks.block((x, by + 1, z)) or 0      # (getHeightForCamera: under a sturdy face water is as high as its block)
        whole = above in self.blocks.water or above and TABLES.is_cube(above)
        return deep, self._is_water(x, by, z) and bool(whole or eyes <= by + f32(8.0 / 9.0))

    def _is_water(self, x: int, y: int, z: int) -> bool:
        return self.blocks.block((x, y, z)) in self.blocks.water

    def box(self, pos=None) -> tuple:
        x, y, z = pos or self.pos
        w = self.half
        return (x - w, y, z - w, x + w, y + self.height, z + w)

    def state(self, x: float, y: float, z: float) -> int:
        return self.blocks.block((math.floor(x), math.floor(y), math.floor(z))) or 0

    def on_pos(self, down: float) -> int:
        """Entity.getOnPos(down): the block it stands on, as far under its feet."""
        if self.under is None:
            return self.state(self.pos[0], self.pos[1] - down, self.pos[2])
        x, y, z = self.under
        state = self.blocks.block(self.under) or 0
        flags = TABLES.tags_of(state)
        if down > 1.0e-5 and not (down <= 0.5 and flags & FENCE or flags & WALL_OR_GATE):
            return self.blocks.block((x, math.floor(self.pos[1] - down), z)) or 0
        return state

    def climbs(self) -> bool:           # LivingEntity.onClimbable
        return bool(TABLES.tags_of(self.state(*self.pos)) & CLIMBABLE)

    def _find_support(self, moved_by: tuple | None) -> None:
        """Entity.checkSupportingBlock: of the blocks a sliver under its feet touches, the nearest."""
        def nearest(area: tuple):
            best = None
            for z in range(math.floor(area[2]) - 1, math.floor(area[5]) + 2):
                for y in range(math.floor(area[1]) - 1, math.floor(area[4]) + 2):
                    for x in range(math.floor(area[0]) - 1, math.floor(area[3]) + 2):
                        state = self.blocks.block((x, y, z))
                        shape = self.blocks.shape_of(state, (x, y, z), self) if state else None
                        if shape and any(meet(moved(b, x, y, z), area) for b in shape[1]):
                            far = (x + 0.5 - self.pos[0]) ** 2 + (y + 0.5 - self.pos[1]) ** 2 + (z + 0.5 - self.pos[2]) ** 2
                            if best is None or (far, -y, -z, -x) < best[0]:
                                best = ((far, -y, -z, -x), (x, y, z))
            return best and best[1]
        if not self.on_ground:
            self.under = None
            return
        box = self.box()
        area = (box[0], box[1] - 1.0e-6, box[2], box[3], box[1], box[5])
        self.under = nearest(area) or (nearest(moved(area, -moved_by[0], 0.0, -moved_by[2])) if moved_by else None)

    def _over_no_edge(self, x: float, z: float) -> tuple[float, float]:
        """Player.maybeBackOffFromEdge"""
        def falls(dx: float, dz: float, deep: float) -> bool:
            b = self.box()
            return not self.blocks.shapes((b[0] + EPS + dx, b[1] - deep - EPS, b[2] + EPS + dz, b[3] - EPS + dx, b[1], b[5] - EPS + dz), self)

        def less(d: float) -> float:
            return 0.0 if abs(d) <= 0.05 else d - math.copysign(0.05, d)
        if not self.on_ground and (self.fell >= self.step or falls(0.0, 0.0, self.step - self.fell)):
            return x, z
        while x != 0 and falls(x, 0.0, self.step):
            x = less(x)
        while z != 0 and falls(0.0, z, self.step):
            z = less(z)
        while x != 0 and z != 0 and falls(x, z, self.step):
            x, z = less(x), less(z)
        return x, z

    def move(self) -> None:
        """Entity.move(MoverType.SELF, getDeltaMovement())"""
        way = list(self.vel)
        if self.stuck:
            way = [a * b for a, b in zip(way, self.stuck)]
            self.stuck, self.vel = None, [0.0, 0.0, 0.0]
        if self.sneaks and way[1] <= 0:
            way[0], way[2] = self._over_no_edge(way[0], way[2])
        box = self.box()
        got = stopped(self.blocks.shapes(towards(box, *way), self), box, tuple(way)) if any(way) else tuple(way)
        down = way[1] != got[1] and way[1] < 0
        if (down or self.on_ground) and (got[0] != way[0] or got[2] != way[2]):
            got = self._up(box, way, got, down)
        if sum(v * v for v in got) > EPS or sum(v * v for v in way) - sum(v * v for v in got) < EPS:
            self.pos = [a + b for a, b in zip(self.pos, got)]
        x_hit, z_hit = abs(way[0] - got[0]) >= 9.999999747378752e-06, abs(way[2] - got[2]) >= 9.999999747378752e-06
        self.beside = x_hit or z_hit
        self.on_ground = way[1] != got[1] and way[1] < 0
        self._find_support(got)
        self.fell = 0.0 if self.on_ground or got[1] > 0 else self.fell - min(got[1], 0.0)
        if x_hit:                       # restituteMovementAfterCollisions
            self.vel[0] = 0.0
        if z_hit:
            self.vel[2] = 0.0
        if way[1] != got[1]:
            bounce = TABLES.material(self.on_pos(0.20000000298023224))[3] if self.on_ground and not self.sneaks and -self.vel[1] > 0.08 else 0.0
            if bounce:
                share = got[1] / self.vel[1]
                self.vel[1] = (share * 0.08 - self.vel[1]) * (1.0 + share * (0.9800000190734863 - 1.0)) * f32(bounce)
            else:
                self.vel[1] = 0.0
        slowed = self._speed_factor()
        self.vel[0] *= slowed
        self.vel[2] *= slowed

    def _up(self, box: tuple, way: list, got: tuple, down: bool) -> tuple:
        """...and up onto what is in the way, if that is no higher than a step."""
        stands = moved(box, 0.0, got[1], 0.0) if down else box
        area = towards(stands, way[0], self.step, way[2])
        shapes = self.blocks.shapes(area if down else towards(area, 0.0, -9.999999747378752e-06, 0.0), self)
        heights = {f32(y - stands[1]) for ys, _ in shapes for y in ys}
        for up in sorted(h for h in heights if 0.0 <= h <= self.step and h != f32(got[1])):
            tried = stopped(shapes, stands, (way[0], up, way[2]))
            if tried[0] ** 2 + tried[2] ** 2 > got[0] ** 2 + got[2] ** 2:
                return tried[0], tried[1] - (box[1] - stands[1]), tried[2]
        return got

    def _speed_factor(self) -> float:
        inside = TABLES.material(self.state(*self.pos))
        return f32(inside[1]) if inside[1] != 1.0 else f32(TABLES.material(self.on_pos(0.500001))[1])

    def tick(self) -> None:
        """A tick of LocalPlayer's: baseTick (updateFluidInteraction, updateSwimming), aiStep with applyInput in it, updatePlayerPose. (Who
        sprints goes on: what stops a sprint is no matter of where one goes.)"""
        self.blocks.known.clear()
        under = self.eyes_in_water      # (isUnderWater goes by what the tick before found: wasUnderwater)
        deep, self.eyes_in_water = self.water() if self.blocks.water else (0.0, False)
        wet = deep > 0
        if wet:
            self.fell = 0.0
        self.swims = self.poses and self.sprints and wet and (self.swims or under and self._is_water(*(math.floor(v) for v in self.pos)))
        # "crouching = !flying && !isSwimming() && !isPassenger() && canPlayerFit...(CROUCHING) && (isShiftKeyDown() || ...!canPlayerFit...(STANDING))"
        # - or it crawls (isVisuallyCrawling). (What there is room for its last tick has found: its pose says it.)
        slowly = self.sneaks or self.pose is CROUCHES
        if self.pose is LIES:
            slowly = not wet or not self.swims and self._has_room(CROUCHES) and (self.sneaks or not self._has_room(STANDS))
        if wet and self.sneaks:         # goDownInWater
            self.vel[1] -= 0.03999999910593033
        self.delay = max(self.delay - 1, 0)
        if self.vel[0] ** 2 + self.vel[2] ** 2 < 9.0e-6:
            self.vel[0] = self.vel[2] = 0.0
        if abs(self.vel[1]) < 0.003:
            self.vel[1] = 0.0
        # modifyInput: 0.98, less of who sneaks - and as far as a square reaches, of who goes askew
        length = math.hypot(self.left, self.forward)
        xxa = zza = 0.0
        if length:
            each = f32(0.98) * (f32(0.3) if slowly else 1.0)
            x, z = self.left / length, self.forward / length
            reach = math.sqrt(1.0 + (min(abs(x), abs(z)) / max(abs(x), abs(z))) ** 2)
            most = min(f32(length * each * reach), 1.0)
            xxa, zza = f32(x * most), f32(z * most)
        if not self.jumps:
            self.delay = 0
        elif wet and (not self.on_ground or deep > 0.4):        # jumpInLiquid
            self.vel[1] += 0.03999999910593033
        elif (self.on_ground or wet) and self.delay == 0:
            inside, below = TABLES.material(self.state(*self.pos))[2], TABLES.material(self.on_pos(0.500001))[2]
            power = f32(f32(0.42) * f32(inside if inside != 1.0 else below))
            self.vel[1] = max(power, self.vel[1])
            if self.sprints:
                angle = f32(f32(self.yaw) * f32(0.017453292))
                self.vel[0] += -sin(angle) * 0.2
                self.vel[2] += cos(angle) * 0.2
            self.delay = 10
        if wet:
            self._travels_in_water(xxa, zza)
        else:
            self._travels_in_air(xxa, zza)
        self._blocks_act()
        self.take_pose()

    def _pushes(self, xxa: float, zza: float, speed: float) -> None:
        """Entity.moveRelative"""
        if xxa or zza:
            size = xxa * xxa + zza * zza
            if size > 1:
                xxa, zza = xxa / math.sqrt(size), zza / math.sqrt(size)
            angle = f32(f32(self.yaw) * f32(0.017453292))
            s, c = sin(angle), cos(angle)
            self.vel[0] += xxa * speed * c - zza * speed * s
            self.vel[2] += zza * speed * c + xxa * speed * s

    def _travels_in_water(self, xxa: float, zza: float) -> None:
        """Player.travel (who swims goes where it looks: level), LivingEntity.travelInWater, jumpOutOfFluid"""
        if self.swims:
            self.vel[1] += (0.0 - self.vel[1]) * 0.06
        was = self.pos[1]
        self._pushes(xxa, zza, f32(0.02))
        self.move()
        if self.beside and self.climbs():
            self.vel[1] = 0.2
        slowed = f32(0.9) if self.sprints else f32(0.8)
        self.vel = [self.vel[0] * slowed, self.vel[1] * 0.800000011920929, self.vel[2] * slowed]
        if not self.sprints:            # getFluidFallingAdjustedMovement
            self.vel[1] -= 0.08 / 16.0
        if self.beside:                 # isFree: no block there and nothing wet
            box = moved(self.box(), self.vel[0], self.vel[1] + 0.6000000238418579 - self.pos[1] + was, self.vel[2])
            cells = [range(math.floor(box[a]), math.ceil(box[a + 3])) for a in range(3)]
            if not self.blocks.shapes(box, self) and not any(self._is_water(x, y, z) for x in cells[0] for y in cells[1] for z in cells[2]):
                self.vel[1] = 0.30000001192092896

    def _travels_in_air(self, xxa: float, zza: float) -> None:
        friction = f32(TABLES.material(self.on_pos(0.500001))[0]) if self.on_ground else 1.0
        speed = f32(self.speed * 1.2999999523162842) if self.sprints else f32(self.speed)
        if not self.on_ground:
            speed = f32(0.025999999) if self.sprints else f32(0.02)
        elif friction > 0.6000000238418579:
            speed = f32(speed * f32(f32(0.21600002) / f32(f32(friction * friction) * friction)))
        self._pushes(xxa, zza, speed)
        if self.climbs():               # handleOnClimbable
            self.fell = 0.0
            self.vel[0] = max(min(self.vel[0], 0.15000000596046448), -0.15000000596046448)
            self.vel[2] = max(min(self.vel[2], 0.15000000596046448), -0.15000000596046448)
            self.vel[1] = max(self.vel[1], 0.0 if self.sneaks else -0.15000000596046448)
        self.move()
        if (self.beside or self.jumps) and (self.climbs() or self.was_in_snow and self.leather_boots):
            self.vel[1] = 0.2
        drag = f32(friction * f32(0.91))
        self.vel = [self.vel[0] * drag, (self.vel[1] - 0.08) * 0.9800000190734863, self.vel[2] * drag]

    def _blocks_act(self) -> None:
        """applyEffectsFromBlocks, as far as it is a matter of where it goes."""
        if self.on_ground and TABLES.material(self.on_pos(1.0e-5))[4] & STEP_SLIME and not self.sneaks and abs(self.vel[1]) < 0.1:
            slowed = 0.4 + abs(self.vel[1]) * 0.2
            self.vel[0] *= slowed
            self.vel[2] *= slowed
        self.was_in_snow, self.in_snow = self.in_snow, False
        box = self.box()
        for x in range(math.floor(box[0] + 1.0e-5), math.floor(box[3] - 1.0e-5) + 1):
            for y in range(math.floor(box[1] + 1.0e-5), math.floor(box[4] - 1.0e-5) + 1):
                for z in range(math.floor(box[2] + 1.0e-5), math.floor(box[5] - 1.0e-5) + 1):
                    inside = TABLES.material(self.blocks.block((x, y, z)) or 0)[5]
                    if inside == "kInsideWeb":
                        self.stuck, self.fell = (0.25, 0.05000000074505806, 0.25), 0.0
                    elif inside == "kInsidePowderSnow":
                        self.in_snow = True
                        self.stuck, self.fell = (0.8999999761581421, 1.5, 0.8999999761581421), 0.0
                    elif inside in ("kInsideBerryBush", "kInsideBerries"):
                        self.stuck, self.fell = (0.800000011920929, 0.75, 0.800000011920929), 0.0
                    elif inside == "kInsideHoney":
                        self._slides(x, z)

    def _slides(self, x: int, z: int) -> None:
        """HoneyBlock.entityInside: down its side no faster than a twentieth of a block."""
        if self.on_ground or self.vel[1] / 0.9800000190734863 + 0.08 >= -0.08:
            return
        near = 0.4375 + 0.30000001192092896
        if abs(x + 0.5 - self.pos[0]) + EPS > near or abs(z + 0.5 - self.pos[2]) + EPS > near:
            down = self.vel[1] / 0.9800000190734863 + 0.08
            share = -0.05 / down if down < -0.13 else 1.0
            self.vel = [self.vel[0] * share, (-0.05 - 0.08) * 0.9800000190734863, self.vel[2] * share]
            self.fell = 0.0

    # -- what it says of it
    def packet(self) -> tuple[str, bytes] | None:
        """LocalPlayer.sendPosition: what goes to the server behind this tick, None for nothing."""
        self.reminder += 1
        flags = (1 if self.on_ground else 0) | (2 if self.beside else 0)
        move = sum((a - b) ** 2 for a, b in zip(self.pos, self.said)) > 2.0e-4 ** 2 or self.reminder >= 20
        if not move and self.on_ground == self.said_ground and self.beside == self.said_beside:
            return None
        self.said_ground, self.said_beside = self.on_ground, self.beside
        if not move:
            return "move_player_status_only", bytes([flags])
        self.said, self.reminder = tuple(self.pos), 0
        return "move_player_pos", struct.pack(">dddB", *self.pos, flags)

    def put(self, pos: tuple) -> None:
        """handleMovePlayer, of a server that says where it is: there, and still."""
        self.pos, self.vel, self.said = [float(v) for v in pos], [0.0, 0.0, 0.0], tuple(pos)


def put_back(blocks: Blocks, was: tuple, to: tuple, excused: bool = False, height: float = f32(1.8), on_ground: bool = True) -> str:
    """What a vanilla server says to who was there and says that it is `to` now, and has no velocity or web to its name: "" it
    is believed; "wrongly", "into something"."""
    w = 0.30000001192092896
    old = (was[0] - w, was[1], was[2] - w, was[0] + w, was[1] + height, was[2] + w)
    new = (to[0] - w, to[1], to[2] - w, to[0] + w, to[1] + height, to[2] + w)
    way = [b - a for a, b in zip(was, to)]
    if not any(way):
        return ""
    if math.dist(was, to) < 12:
        body = Body(blocks, was)
        got = stopped(blocks.shapes(towards(old, *way)), old, tuple(way))
        down = way[1] != got[1] and way[1] < 0
        if (down or on_ground) and (got[0] != way[0] or got[2] != way[2]):
            got = body._up(old, way, got, down)
        if not excused and (way[0] - got[0]) ** 2 + (way[2] - got[2]) ** 2 > 0.0625 and not blocks.shapes(old):
            return "wrongly"
    less = 9.999999747378752e-06
    old, new = (tuple(v + (less if i < 3 else -less) for i, v in enumerate(b)) for b in (old, new))
    if any(not any(meet(b, old, EPS) for b in boxes) for _, boxes in blocks.shapes(new)):
        return "into something"
    return ""


# ----------------------------------------------------------------------------- what one is led over

# A block of each kind that a client meets on its way and that is no plain cube, by what /setblock takes; what it needs to stand on
# or beside it comes with it (track).
LED_OVER = (
    "stone", "oak_slab[type=bottom]", "oak_slab[type=top]", "oak_stairs[facing=south]", "oak_stairs[facing=north]", "oak_stairs[facing=east]",
    "oak_stairs[facing=south,half=top]", "oak_fence", "cobblestone_wall", "oak_fence_gate", "oak_fence_gate[open=true]", "glass_pane", "iron_bars",
    "oak_door[facing=south,open=false]", "oak_door[facing=south,open=true]", "oak_trapdoor[half=bottom]", "oak_trapdoor[half=top]",
    "oak_trapdoor[half=bottom,open=true,facing=north]", "ladder[facing=north]", "scaffolding[distance=0]", "white_carpet", "snow[layers=2]", "snow[layers=5]", "snow[layers=8]",
    "soul_sand", "honey_block", "slime_block", "ice", "blue_ice", "mud", "dirt_path", "powder_snow", "cobweb", "sweet_berry_bush[age=3]", "cactus",
    "white_bed[part=foot,facing=south]", "chest", "ender_chest", "anvil", "hopper", "cauldron", "composter", "brewing_stand", "enchanting_table", "end_portal_frame",
    "daylight_detector", "lectern", "grindstone[face=floor]", "stonecutter", "bell", "lantern", "flower_pot", "skeleton_skull", "decorated_pot", "conduit",
    "end_rod[facing=up]", "lightning_rod[facing=up]", "sea_pickle[pickles=4,waterlogged=false]", "turtle_egg[eggs=4]", "candle[candles=4]", "azalea",
    "chorus_plant", "dragon_egg", "amethyst_cluster[facing=up]", "sniffer_egg", "iron_chain[axis=y]", "piston_head[facing=up]", "repeater", "cake")
UNDER = {"sweet_berry_bush": "dirt", "cactus": "sand", "turtle_egg": "sand", "chorus_plant": "end_stone", "scaffolding": "stone"}     # (else the ground will do)


def track(block: str) -> list[tuple]:
    """((x, y, z), the block) of a place to lead one through, from its (0.., 0, 0) towards the south: two of them in its way, one behind the
    other; one beside; one a step up, on a stone; and one over the head of who has come that far. Four blocks wide, eleven long."""
    name = block.split("[")[0]
    out: list[tuple] = []

    def put(x: int, y: int, z: int) -> None:
        if name in UNDER:
            out.append(((x, y - 1, z), UNDER[name]))
        elif y:
            out.append(((x, y - 1, z), "stone"))
        if name == "ladder":
            out.append(((x, y, z + 1), "stone"))
        out.append(((x, y, z), block))
        if name == "oak_door":
            out.append(((x, y + 1, z), block[:-1] + ",half=upper]"))
        if name == "white_bed":
            out.append(((x, y, z + 1), block.replace("foot", "head")))
    put(1, 0, 3)
    if name not in ("ladder", "white_bed"):
        put(1, 0, 4)
    put(2, 0, 6)
    put(1, 1, 8)
    return out


# What hangs in a passage that is one block wide, over who has to stoop there anyway.
LOW_OVER = ("pointed_dripstone[vertical_direction=down,thickness=tip]", "pointed_dripstone[vertical_direction=down,thickness=frustum]", "oak_slab[type=top]",
            "oak_trapdoor[half=top]", "oak_stairs[facing=south,half=top]", "oak_stairs[facing=west,half=top]", "lantern[hanging=true]", "bell[attachment=ceiling]",
            "grindstone[face=ceiling]", "amethyst_cluster[facing=down]", "end_rod[facing=down]", "cobweb", "iron_bars", "powder_snow")


def passage(block: str) -> list[tuple]:
    """((x, y, z), the block) of a passage from its (1, 0, 0) towards the south, three blocks wide with its walls and twelve long: open; the
    block over the way, twice; a tunnel one block high, the block in its roof; open; under slabs; open to the end."""
    out = [((x, y, z), "stone") for x in (0, 2) for y in (0, 1) for z in range(12)] + [((1, 2, z), "stone") for z in range(12)]
    out += [((1, 0, 12), "stone"), ((1, 1, 12), "stone"), ((1, 0, -1), "stone"), ((1, 1, -1), "stone")]
    out += [((1, 1, z), block) for z in (1, 2, 5, 7)] + [((1, 1, z), "stone") for z in (4, 6)] + [((1, 1, 9), "oak_slab[type=top]")]
    return out


# WAYS, of a passage: from its open end and out of its tunnel.
STOOPS = (("sneaks", (1.5, 0.0, 0.4), 2.0, "S"), ("crawls", (1.45, 0.0, 4.5), -3.0, "W"), ("walks", (1.4, 0.0, 0.4), 3.0, "W"),
          ("crawls, sneaking", (1.55, 0.0, 4.6), 2.0, "S"), ("crawls and jumps", (1.5, 0.0, 6.4), 1.0, "J"), ("crawls back", (1.5, 0.0, 6.5), 178.0, "W"))


def basin(roof: str) -> list[tuple]:
    """...of a passage under water: two blocks deep, and one where `roof` closes it."""
    out = [((x, y, z), "stone") for x in (0, 2) for y in (0, 1) for z in range(-1, 12)]
    out += [((1, y, z), "stone") for y in (0, 1) for z in (-1, 11)] + [((1, 1, z), roof) for z in (4, 5, 6)]
    return out + [((1, y, z), "water") for y in (0, 1) for z in range(11) if y == 0 or z not in (4, 5, 6)]


SWIMS = (("swims", (1.5, 0.2, 0.6), 1.0, "R"), ("swims, askew", (1.4, 0.1, 0.5), -8.0, "R"), ("swims up", (1.5, 0.2, 7.5), 0.0, "RJ"), ("sinks", (1.5, 0.9, 1.5), 0.0, "S"),
         ("wades", (1.5, 0.0, 0.5), 3.0, "W"), ("treads water", (1.5, 0.3, 1.0), 0.0, "J"))


# How: its name, where it begins (from the corner of the track), how it is turned, and its keys - Walks, Runs, Sneaks, Jumps.
WAYS = (("walks", (1.4, 0.0, 0.5), -6.0, "W"), ("runs and jumps", (1.7, 0.0, 0.4), 4.0, "RJ"), ("sneaks", (1.62, 0.0, 1.9), -14.0, "S"),
        ("falls on it, running", (1.5, 4.2, 1.2), -3.0, "R"))


def keys(body: Body, turned: float, held: str) -> None:
    body.yaw, body.forward = turned, 1
    body.sprints, body.sneaks, body.jumps = "R" in held, "S" in held, "J" in held
    body.take_pose()            # (it has been there for some ticks, and still: what it would be in by now)
