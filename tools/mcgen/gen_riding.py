# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: who can sit on whom, and where.

Emitted file:
  riding.hpp  kRows: per entity type where those it carries sit and where it sits on what carries it (EntityAttachments,
              of a grown one and of a young one), how many it takes, which of its classes says who steers it, where one
              gets off it, and what else a class or a tag says of riding.

The points are the jar's own (gamedata/entities.json, statics.json: EntityDimensions with its attachments). What is said in
code is a word of the tables below, by class. Every entity class that declares one of RIDING is in the table of that method,
or the generator stops: a class that is new, or says something it did not, has to be read (`mcgen.py pseudo`) before it is
entered. docs/conventions/riding.md.
"""
from __future__ import annotations

import re
import struct
import zipfile

import gen_tags
import mcgen
import pseudo
from mcgen import die, jar_for

# ---- Entity.getPassengerAttachmentPoint: the point of the passenger's place in the list (getClamped), but for these.
SEAT = {
    "Camel": "kSeatCamel",              # by its pose, and by how far it is on its way up or down
    "AbstractHorse": "kSeatHorse",      # the point, and what its rearing makes of it (standAnimO)
    "Llama": "kSeatPoints",             # Entity's again, past AbstractHorse's
    "Strider": "kSeatPoints",           # (on the server: "super.getPassengerAttachmentPoint")
    "AbstractCubeMob": "kSeatCube",     # its height, less a sixty-fourth for each of its sizes
    "AbstractBoat": "kSeatBoat",        # one in the middle, two behind each other
    "AbstractMinecart": "kSeatCart",    # the point - and its floor for a villager and a wandering trader
}
# ---- Entity.canAddPassenger ("passengers.isEmpty()"): how many it may have before it takes another, and the fluid its eyes
# are not in as it does. (Camel's is "getPassengers().size() <= 2": three.) couldAcceptPassenger: whether it takes any.
ROOM = {
    "Marker": (0, None), "OminousItemSpawner": (0, None), "Camel": (3, None), "HappyGhast": (4, None), "AbstractNautilus": (1, None),
    "Strider": (1, "kEyesLava"), "AbstractBoat": (2, "kEyesWater"),
}
MAX_PASSENGERS = {"AbstractBoat": 2, "AbstractChestBoat": 1}   # getMaxPassengers
NO_PASSENGER = {"Marker", "OminousItemSpawner"}                # couldAcceptPassenger: false
# ---- getControllingPassenger (Entity's: null).
DRIVER = {
    "Mob": "kDriverMob",                # a Mob that rides in front, and is no #non_controlling_rider - unless it has NoAI
    "AbstractHorse": "kDriverSaddle",   # saddled: the player in front; else Mob's
    "AbstractNautilus": "kDriverSaddle",
    "HappyGhast": "kDriverHarness",     # harnessed, and not standing still for somebody: the player in front; else Mob's
    "Pig": "kDriverStick",              # saddled: the player in front who holds its item on a stick; else Mob's
    "Strider": "kDriverStick",
    "AbstractBoat": "kDriverBoat",      # the player in front
}
# ---- getDismountLocationForPassenger (Entity's: on top of it).
EXIT = {
    "Animal": "kExitAnimal", "AbstractHorse": "kExitHorse", "HappyGhast": "kExitTop", "Strider": "kExitStrider",
    "AbstractBoat": "kExitBoat", "AbstractMinecart": "kExitCart",
}
NEVER_RIDES = {"EnderDragon", "WitherBoss", "Warden"}          # canRide: false
# getVehicleAttachmentPoint: on what is no wider than itself, this high (times its scale); else its point.
SPIDERS = {"Spider": 0.3125, "CaveSpider": 0.21875}
# positionRider, behind Entity's: the rider's body is turned as its own (kTurnsBody) - and a boat turns who is in it, which is
# the boats' own (server/entities/boats.cpp). Minecart's is the client's.
TURNS_BODY = {"Chicken", "AbstractHorse"}
# rideTick, behind LivingEntity's: its body is turned as that of the PathfinderMob it steers.
BODY_OF_MOUNT = {"AbstractSkeleton", "Drowned"}

# Every other class that declares one of the methods, and why it needs no word here.
READ = {
    "positionRider": {"AbstractBoat", "Minecart"},
    "rideTick": {"LivingEntity", "Player", "ServerPlayer"},
    "startRiding": {"Mob",              # a leash is dropped
                    "Shulker",          # it sits on what it rides: setAttachFace(DOWN)
                    "Piglin",           # a young one gets on top of whoever rides a hoglin (getTopPassenger)
                    "ServerPlayer"},    # its client is told where it sits, and on what
    "stopRiding": {"LivingEntity", "Shulker"},
    "addPassenger": {"Marker", "OminousItemSpawner", "AbstractHorse", "HappyGhast"},
    "removePassenger": {"HappyGhast", "Cushion"},
    "removeVehicle": {"Player", "ServerPlayer"},
    "getPassengerRidingPosition": {"LivingEntity"},
    "onPassengerTurned": {"AbstractBoat"},
    "isPushable": {"LivingEntity", "Bat", "AbstractHorse", "Parrot", "ArmorStand", "Creaking", "Warden", "AbstractBoat", "AbstractMinecart"},
    "isClientAuthoritative": {"Player"},
}
RIDING = {"getPassengerAttachmentPoint": set(SEAT), "canAddPassenger": set(ROOM), "couldAcceptPassenger": NO_PASSENGER,
          "getControllingPassenger": set(DRIVER), "getDismountLocationForPassenger": set(EXIT), "canRide": NEVER_RIDES,
          "getVehicleAttachmentPoint": set(SPIDERS), "getMaxPassengers": set(MAX_PASSENGERS),
          "positionRider": TURNS_BODY | READ["positionRider"], "rideTick": BODY_OF_MOUNT | READ["rideTick"],
          **{m: c for m, c in READ.items() if m not in ("positionRider", "rideTick")},
          "canControlVehicle": set(), "dismountsUnderwater": set(), "ejectPassengers": set(), "dismountTo": set()}

# What a tag of entity types says, and the bit it is.
TAGS = {"can_float_while_ridden": "kFloatsRidden", "dismounts_underwater": "kDismountsUnderwater", "non_controlling_rider": "kSteersNothing", "can_turn_in_boats": "kTurnsInBoats",
        "cannot_be_pushed_onto_boats": "kBoardsNoBoat", "cannot_be_dismounted_by_item_usage": "kHeldFast"}
FLAGS = ["kCarriesNobody", "kNeverRides", "kTurnsBody", "kBodyOfMount", "kLowInCarts", *TAGS.values(), "kAnimal"]


def f32(v: float) -> float:
    return struct.unpack("<f", struct.pack("<f", v))[0]


def _declares(version: str) -> dict[str, set[str]]:
    """{method of RIDING: the entity classes of the jar that declare it, but Entity}."""
    out: dict[str, set[str]] = {m: set() for m in RIDING}
    named = []
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        for n in sorted(z.namelist()):
            if re.match(r"net/minecraft/(world/entity|server/level)/[\w/$]+\.class$", n):
                code = z.read(n)
                if any(m.encode() in code for m in RIDING):
                    named.append(n[:-6].replace("/", "."))
    for fq in named:
        cls = fq.rsplit(".", 1)[1]
        for line in pseudo.pseudo(mcgen.javap_text(version, mcgen.JAVAP_CODE, [fq]), None, fields=False).splitlines():
            m = re.match(r"^  (?! )(?:[\w.$<>\[\]?, ]+ )?([\w$<>]+)\(.*\)(?: throws [\w, ]+)?(?: \{|;)$", line)
            if m and m.group(1) in out and cls != "Entity":
                out[m.group(1)].add(cls)
    return out


def emit(hdr: str, version: str, game: dict, entity_ids: dict[str, int], cdouble) -> str:
    tags = gen_tags.tags
    types = game["entities"]["types"]
    chains = [t["class"] for t in types]
    entities = {c for chain in chains for c in chain}
    problems = []
    for method, classes in _declares(version).items():
        # (What is no entity type's class - a mock of the game tests, PiglinAi, DismountHelper - is not asked.)
        has = {c for c in classes if c in entities or c in ("Player", "ServerPlayer")}
        if has != RIDING[method]:
            problems.append(f"{method}: declared by {sorted(has - RIDING[method])} and not entered, entered of "
                            f"{sorted(RIDING[method] - has)} and not declared")
    if problems:
        die("gen_riding: what a class says of riding is not what was read (mcgen.py pseudo; then its tables):\n       " +
            "\n       ".join(problems))

    statics = {c.rsplit(".", 1)[1]: v for c, v in game["statics"].items() if isinstance(v, dict)}
    points: list[tuple[float, float, float]] = []
    seen: dict[tuple, int] = {}

    def entered(places: list[list[float]]) -> int:
        key = tuple(tuple(float(v) for v in p) for p in places)
        if key not in seen:
            seen[key] = len(points)
            points.extend(key)
        return seen[key]

    def scaled(attachments: dict, by: float) -> dict:
        return {k: [[v * f32(by) for v in p] for p in ps] for k, ps in attachments.items()}

    def seats(attachments: dict) -> tuple[str, int]:
        vehicle = attachments["VEHICLE"]
        if len(vehicle) != 1:
            die("gen_riding: an entity with more than one place to sit by")
        riders = attachments["PASSENGER"]
        return (f"{{{entered(riders)}, {len(riders)}, {{{', '.join(cdouble(v) for v in vehicle[0])}}}}}", len(riders))

    tags.table("riding::kRows", len(entity_ids), of="entity_type", first="riding::kRows[0].flags", width=2)
    of_tags = {bit: tags.column("riding::kRows", 1 << FLAGS.index(bit), [("entity_type", tag, 1 << FLAGS.index(bit)), (None, None, 0)])
               for tag, bit in TAGS.items()}
    nearest = lambda chain, table, other: next((table[c] for c in chain if c in table), other)     # noqa: E731
    rows = {}
    for t in types:
        chain, name = t["class"], t["name"].split(":", 1)[1]
        grown = t["attachments"]
        # A young one's: LivingEntity.getDefaultDimensions, "getType().getDimensions().scale(getAgeScale())" - or, of a class that
        # has its own, those. (AbstractChestedHorse makes them of its type in its constructor.)
        own = next((c for c in chain if "BABY_DIMENSIONS" in statics.get(c, {})), None)
        if own:
            young = statics[own]["BABY_DIMENSIONS"]["attachments"]["attachments"]
        elif "Camel" in chain:
            young = statics["Camel"]["BABY_STANDING_DIMENSIONS"]["attachments"]["attachments"]
        elif "AbstractChestedHorse" in chain:
            # "withAttachments(builder().attach(PASSENGER, 0, type.getHeight() + 0.03125f, -0.3125f)).scale(0.5f)"
            young = scaled({**grown, "PASSENGER": [[0.0, f32(f32(t["height"]) + 0.03125), -0.3125]]}, 0.5)
        else:
            young = scaled(grown, 0.5)
        room, eyes = nearest(chain, ROOM, (1, None))
        if "AbstractBoat" in chain:
            room = nearest(chain, MAX_PASSENGERS, 0)
        flags = []
        # Entity.startRiding: "if (!entityToRide.couldAcceptPassenger()) return false", "!entityToRide.type.canSerialize()": nobody
        # sits on a player, a hook, a knot of a leash, a bolt of lightning.
        if set(chain) & NO_PASSENGER or not t["serialize"]:
            flags.append("kCarriesNobody")
        if set(chain) & NEVER_RIDES:
            flags.append("kNeverRides")
        if set(chain) & TURNS_BODY:
            flags.append("kTurnsBody")
        if set(chain) & BODY_OF_MOUNT:
            flags.append("kBodyOfMount")
        if set(chain) & {"Villager", "WanderingTrader"}:       # AbstractMinecart.getPassengerAttachmentPoint
            flags.append("kLowInCarts")
        if "Animal" in chain:                                  # Camel's and AbstractBoat's: "passenger instanceof Animal"
            flags.append("kAnimal")
        flags += [bit for bit, members in of_tags.items() if members[entity_ids[name]]]
        climbs = nearest(chain, SPIDERS, 0.0)
        rows[entity_ids[name]] = (
            f"    {{{seats(grown)[0]}, {seats(young)[0]}, {cdouble(climbs)}, {nearest(chain, SEAT, 'kSeatPoints')}, {room}, "
            f"{eyes or 'kEyesAnywhere'}, {nearest(chain, DRIVER, 'kDriverNobody')}, {nearest(chain, EXIT, 'kExitTop')}, "
            f"{' | '.join(flags) or '0'}}},  // {name}\n")
    if sorted(rows) != list(range(len(entity_ids))):
        die("gamedata/entities.json does not list every entity type")

    enums = {
        "Entity.getPassengerAttachmentPoint, by class: where who sits on it sits": ["kSeatPoints", *dict.fromkeys(v for v in SEAT.values() if v != "kSeatPoints")],
        "canAddPassenger: the fluid its eyes must not be in": ["kEyesAnywhere", "kEyesWater", "kEyesLava"],
        "getControllingPassenger: who steers it": ["kDriverNobody", *dict.fromkeys(DRIVER.values())],
        "getDismountLocationForPassenger: where who gets off it goes": ["kExitTop", *dict.fromkeys(v for v in EXIT.values() if v != "kExitTop")],
    }
    o = [hdr, '\n#include "entities.hpp"\n\n'
         "// Who can sit on whom, and where (tools/mcgen/gen_riding.py; docs/conventions/riding.md).\n"
         "namespace proto::gen::riding {\n"]
    for what, names in enums.items():
        o.append(f"\n// {what}.\n")
        o += [f"inline constexpr unsigned char {n} = {i};\n" for i, n in enumerate(names)]
    o.append("\n// Row::flags. kCarriesNobody: nobody gets on it (couldAcceptPassenger, EntityType.canSerialize); kNeverRides: it gets on\n"
             "// nothing that is not forced on it (canRide); kTurnsBody: the body of who sits on it is turned as its own (positionRider);\n"
             "// kBodyOfMount: its body is turned as that of the mob it steers (rideTick); kLowInCarts: it sits on the floor of a cart;\n"
             "// kFloatsRidden: water bears it while it carries somebody (#can_float_while_ridden: LivingEntity.floatInLiquidWhileRidden);\n"
             "// kDismountsUnderwater: who rides it gets off under water (#dismounts_underwater); kSteersNothing: #non_controlling_rider;\n"
             "// kTurnsInBoats: a boat does not turn it (#can_turn_in_boats); kBoardsNoBoat: #cannot_be_pushed_onto_boats; kAnimal: an\n"
             "// Animal, which sits a little further ahead on a camel and in a boat that carries two; kHeldFast: no spear throws it off\n"
             "// (#cannot_be_dismounted_by_item_usage).\n")
    o += [f"inline constexpr unsigned short {n} = {1 << i};\n" for i, n in enumerate(FLAGS)]
    o.append("""
// EntityAttachments of one size of a type: the points its passengers sit at - kPoints[first .. first + count), the last of them for
// whoever comes behind (getClamped) - and its own, by which it sits (VEHICLE). As it is turned to the south, unscaled.
struct Seats {
    unsigned short first;
    unsigned char count;
    double vehicle[3];
};
struct Row {
    Seats grown, young;
    double climbs;           // a spider's: how high above the point of what is no wider than itself it sits (0: no spider)
    unsigned char seat;      // kSeat*
    unsigned char room;      // so many at once (canAddPassenger)
    unsigned char eyes;      // kEyes*
    unsigned char driver;    // kDriver*
    unsigned char exit;      // kExit*
    unsigned short flags;
};
""")
    o.append(f"\ninline constexpr double kPoints[{len(points)}][3] = {{\n" +
             "".join(f"    {{{', '.join(cdouble(v) for v in p)}}},\n" for p in points) + "};\n")
    o.append("\ninline constexpr Row kRows[entity_type::kCount] = {\n" + "".join(rows[i] for i in sorted(rows)) + "};\n")
    o.append("\n}  // namespace proto::gen::riding\n")
    return "".join(o)
