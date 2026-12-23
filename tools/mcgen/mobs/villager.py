# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: the villager (server/mobs/villager.hpp, mob_villager.cpp, gossips.hpp) - everything of its class but its Brain, which is
tools/mcgen/mobs/villager_brain.py's.

emit() has what a VillagerProfession says of itself (what it asks others for, which blocks beside its workplace it minds, what
is heard as it works), what a GossipType weighs, the experience a level takes, and the two item tags the class asks - in
`gen::mobs::villager`."""
import importlib.util
import re

from mcgen import die

ENTITY = "net.minecraft.world.entity."
NPC = ENTITY + "npc."
GOSSIP = ENTITY + "ai.gossip."

CLASSES = {
    "Villager": {
        "class": NPC + "villager.Villager",
        "hooks": True,
        # What its `loaded` reads. (VillagerData, VillagerDataFinalized: what it is, which one without a mind has too -
        # server/save/entity_tags.cpp. Offers and Inventory are AbstractVillager's, Brain its brain's.)
        "saves": ["FoodLevel", "Gossips", "Xp", "LastRestock", "LastGossipDecay", "RestocksToday"],
        "times": ["LastRestock", "LastGossipDecay"],
        "ambient": "entity.villager.ambient", "ambient_lines": ["if (!this.isSleeping()) goto L9;", "return null;"],
        "stays": True, "baby": (0.49, 0.98, 0.63),
        # (Its biome's kind one time in two, else that of one of the two: its `offspring` hook.)
        "offspring": "villager",
        "offspring_lines": ["biomeRoll = this.random.nextDouble();", "if (biomeRoll >= 0.5d) goto L44;",
                            "type = level.registryAccess().getOrThrow(VillagerType.byBiome(level.getBiome(this.blockPosition())));",
                            "goto L75;", "return this.getBreedOffspring(v1, v2);"],
        "declares": {
            # ---- its brain: which of its class's it has, and when it has another
            "getBrain": "engine", "makeBrain": "ported", "refreshBrain": "ported", "registerBrainGoals": "ported",
            "ageBoundaryReached": "ported",
            # ---- its tick
            "createAttributes": "engine", "customServerAiStep": "ported", "tick": "ported",
            # ---- a hand on it, and who trades
            "mobInteract": "ported", "setUnhappy": "ported", "startTrading": "ported", "setTradingPlayer": "elsewhere",
            "resetSpecialPrices": "ported", "updateSpecialPrices": "ported", "canRestock": "ported", "restock": "ported",
            "needsToRestock": "ported", "allowedToRestock": "ported", "shouldRestock": "ported", "catchUpDemand": "ported",
            "updateDemand": "ported", "resetNumberOfRestocks": "ported", "rewardTradeXp": "ported", "shouldIncreaseLevel": "ported",
            "increaseMerchantCareer": "ported", "updateTrades": "ported", "setOffers": "ported",
            # ---- what it is, how far it is in its trade
            "defineSynchedData": "elsewhere", "createDefaultVillagerData": "elsewhere", "getVillagerData": "ported",
            "setVillagerData": "ported", "getVillagerDataFinalized": "elsewhere", "setVillagerDataFinalized": "elsewhere",
            "getVillagerXp": "ported", "setVillagerXp": "ported", "getTypeName": "elsewhere",
            "get": "left out: what a stack takes of the mob (DataComponentGetter.get, for copyFrom: no path here makes a stack of a mob)",
            "applyImplicitComponents": "elsewhere", "applyImplicitComponent": "elsewhere",
            # ---- how it looks, what is heard of it
            "getDefaultDimensions": "engine", "getAmbientSound": "ported", "getHurtSound": "elsewhere", "getDeathSound": "elsewhere",
            "playWorkSound": "ported", "handleEntityEvent": "client", "removeWhenFarAway": "engine",
            # ---- food, and what it carries
            "canBreed": "ported", "hungry": "ported", "eatUntilFull": "ported", "digestFood": "ported", "eatAndDigestFood": "ported",
            "pickUpItem": "ported", "wantsToPickUp": "ported", "hasExcessFood": "ported", "wantsMoreFood": "ported",
            "countFoodPointsInInventory": "ported", "hasFarmSeeds": "ported",
            # ---- what it thinks of whom
            "setLastHurtByMob": "ported", "getPlayerReputation": "ported", "gossip": "ported", "maybeDecayGossip": "ported",
            "onReputationEventFrom": "ported", "getGossips": "ported", "setGossips": "ported",
            "tellWitnessesThatIWasMurdered": "ported",
            # ---- its village
            "releaseAllPois": "ported", "releasePoi": "ported", "spawnGolemIfNeeded": "ported", "wantsToSpawnGolem": "ported",
            "golemSpawnConditionsMet": "ported", "stopSleeping": "ported",
            # ---- how it comes, what is kept of it, how it goes
            "finalizeSpawn": "ported", "getBreedOffspring": "ported", "thunderHit": "ported", "die": "ported",
            "addAdditionalSaveData": "ported", "readAdditionalSaveData": "ported",
            "postDataManipulated": "left out: what /data does behind an entity whose tag it has changed (EntityDataAccessor.setData): here it only reads",
        },
    },
}

# Its brain is the family villager_brain's, which enters this key again: until it does a villager is a class with no mind
# (gen_brains: a brain that is `left_out` is no brain yet, and a type of such a class does not think).
BRAINS = {"Villager": {"left_out": "tools/mcgen/mobs/villager_brain.py has it"}}

# (AbstractVillager is the family merchant's, which is not here yet: the least that lets a class below it be entered. It goes with
# the merge that brings that family.)
if importlib.util.find_spec("mobs.merchant") is None:
    CLASSES = {"AbstractVillager": {
        "class": NPC + "villager.AbstractVillager",
        "declares": dict.fromkeys([
            "finalizeSpawn", "getUnhappyCounter", "setUnhappyCounter", "getVillagerXp", "defineSynchedData", "setTradingPlayer",
            "getTradingPlayer", "isTrading", "getOffers", "overrideOffers", "overrideXp", "notifyTrade", "rewardTradeXp",
            "showProgressBar", "notifyTradeUpdated", "getNotifyTradeSound", "getTradeUpdatedSound", "playCelebrateSound",
            "addAdditionalSaveData", "readAdditionalSaveData", "teleport", "stopTrading", "die", "addParticlesAroundSelf",
            "canBeLeashed", "getInventory", "getSlot", "updateTrades", "addOffersFromTradeSet", "addOffersFromItemListings",
            "addOffersFromItemListingsWithoutDuplicates", "getRopeHoldPosition", "isClientSide", "stillValid"], "elsewhere"),
    }} | CLASSES

HELD = {
    # (Villager itself too: its methods are read one by one, and one that reads otherwise is to be read again.)
    NPC + "villager.Villager": "86c8b70c3fa6",
    NPC + "villager.VillagerData": "b8e775e48e34",
    NPC + "villager.VillagerDataHolder": "d55de5aee710",
    NPC + "villager.VillagerProfession": "e002e4c7fc8e",
    NPC + "InventoryCarrier": "fbf0f521c9ea",
    ENTITY + "ReputationEventHandler": "1f04311ad1f1",
    ENTITY + "ai.village.ReputationEventType": "db2bdff94480",
    GOSSIP + "GossipContainer": "8829a138348f",
    GOSSIP + "GossipContainer$EntityGossips": "9d6a5dbf1d8b",
    GOSSIP + "GossipContainer$GossipEntry": "23f30d8fd89b",
    GOSSIP + "GossipType": "35f78c8cee77",
    "net.minecraft.world.SimpleContainer": "0693598a18a7",
    "net.minecraft.world.food.VillagerFood": "0a5938c84adf",
}


def _professions(j) -> list[tuple]:
    """(name, items it asks for, blocks it minds, the sound event of its work or None), by the registry's id."""
    text = j.fields_of(NPC + "villager.VillagerProfession")
    ids = {name.split(":", 1)[1]: e["protocol_id"] for name, e in j.static_regs["minecraft:villager_profession"]["entries"].items()}
    blocks = j.static_regs["minecraft:block"]["entries"]
    sounds = {name.split(":", 1)[1].removeprefix("entity.").replace(".", "_").upper(): i for name, i in j.sound_ids.items()
              if name.startswith("minecraft:entity.villager.")}
    out: dict[str, tuple] = {}
    for m in re.finditer(r"^    (?:return )?register\(registry, ([A-Z]+), (.*)\);$", text, re.M):
        name, rest = m.group(1).lower(), m.group(2)
        sound = re.search(r"(?:^|, )(?:SoundEvents\.(\w+)|(null))(?:, Int2ObjectMap\.ofEntries\(.*\))?$", rest)
        sets = re.findall(r"ImmutableSet\.of\(([^()]*)\)", rest)
        if name not in ids or name in out or not sound or len(sets) not in (0, 2):
            die(f"VillagerProfession.bootstrap registers {name}: {rest!r} - tools/mcgen/mobs/villager.py cannot read it")
        asks = [w.strip() for w in sets[0].split(",") if w.strip()] if sets else []
        minds = [w.strip() for w in sets[1].split(",") if w.strip()] if sets else []
        if any(not w.startswith("Items.") for w in asks) or any(not w.startswith("Blocks.") for w in minds):
            die(f"VillagerProfession.bootstrap: {name} asks for {asks} and minds {minds}")
        if sound.group(1) and sound.group(1) not in sounds:
            die(f"VillagerProfession.bootstrap: {name} works with SoundEvents.{sound.group(1)}, which is no sound of a villager")
        out[name] = (name, [j.item_ids["minecraft:" + w[len("Items."):].lower()] for w in asks],
                     [blocks["minecraft:" + w[len("Blocks."):].lower()]["protocol_id"] for w in minds],
                     sounds[sound.group(1)] if sound.group(1) else None)
    if set(out) != set(ids):
        die(f"VillagerProfession.bootstrap registers {sorted(out)}, the registry has {sorted(ids)}")
    return sorted(out.values(), key=lambda p: ids[p[0]])


def emit(j) -> str:
    professions = _professions(j)
    asked: list[int] = []
    minded: list[int] = []
    rows = []
    for name, items, blocks, sound in professions:
        rows.append(f"    {{{len(asked)}, {len(items)}, {len(minded)}, {len(blocks)}, {'kNoSound' if sound is None else sound}}},  // {name}\n")
        asked += items
        minded += blocks
    # GossipType: "MAJOR_NEGATIVE = new GossipType("MAJOR_NEGATIVE", 0, "major_negative", -5, 100, 10, 10);"
    kinds = re.findall(r'^    [A-Z_]+ = new GossipType\("[A-Z_]+", (\d+), "(\w+)", (-?\d+), (\d+), (\d+), (\d+)\);$',
                       j.fields_of(GOSSIP + "GossipType"), re.M)
    if [int(k[0]) for k in kinds] != list(range(5)):
        die(f"GossipType reads {kinds}: server/mobs/gossips.hpp knows five kinds")
    camel = lambda w: "".join(part.capitalize() for part in w.split("_"))     # noqa: E731
    # VillagerData.NEXT_LEVEL_XP_THRESHOLDS: "new int[5][1] = 10;"
    steps = re.findall(r"^    new int\[5\]\[(\d)\] = (\d+);$", j.fields_of(NPC + "villager.VillagerData"), re.M)
    if [int(i) for i, _ in steps] != list(range(5)):
        die(f"VillagerData.NEXT_LEVEL_XP_THRESHOLDS reads {steps}: a villager has five levels")
    return ("// VillagerProfession, by its id: what it asks others for (requestedItems), the blocks about its workplace it minds\n"
            "// (secondaryPoi), and what is heard as it works (workSound; kNoSound: nothing). Its workplace is gen::poi's, what it\n"
            "// sells gen::trades'.\n"
            "struct Profession {\n    unsigned char asks, ask_count;    // kAsks[asks .. asks + ask_count): items\n"
            "    unsigned char minds, mind_count;  // kMinds[minds .. minds + mind_count): blocks\n    unsigned short work_sound;\n};\n"
            f"inline constexpr unsigned short kAsks[] = {{{', '.join(str(i) for i in asked + [0])}}};\n"
            f"inline constexpr unsigned short kMinds[] = {{{', '.join(str(i) for i in minded + [0])}}};\n"
            "inline constexpr Profession kProfessions[] = {\n" + "".join(rows) + "};\n"
            "// GossipType: how much one of it weighs, the most there is of it, and what it loses in a day and as it is told on.\n"
            "struct GossipKind {\n    const char* name;\n    int weight, max, decay_per_day, decay_per_transfer;\n};\n"
            + "".join(f"inline constexpr unsigned kGossip{camel(name)} = {i};\n" for i, name, *_ in kinds)
            + "inline constexpr GossipKind kGossipKinds[] = {\n"
            + "".join(f'    {{"{name}", {weight}, {most}, {day}, {transfer}}},\n' for _, name, weight, most, day, transfer in kinds) + "};\n"
            "// VillagerData.NEXT_LEVEL_XP_THRESHOLDS: the experience it has to have for the level behind this one, by its level.\n"
            f"inline constexpr int kNextLevelXp[] = {{{', '.join(v for _, v in steps)}}};\n"
            + j.ids("kPicksUp", j.tag("item", "villager_picks_up"), "#villager_picks_up: what every one of them picks up")
            + j.ids("kPlantableSeeds", j.tag("item", "villager_plantable_seeds"), "#villager_plantable_seeds: what a farmer sows"))
