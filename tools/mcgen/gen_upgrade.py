# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what the data fixes of the jar have as tables (docs/conventions/old-versions.md) -> upgrade.hpp.

src/nbt/upgrade is a port of the fixes of `net.minecraft.util.datafix` that are later than FROM and touch what a structure can hold.
Its logic is written there by hand; what the jar keeps as long maps is emitted from here: which block entity and which entity an item
carries (V704, V705), what an attribute modifier is called by its UUID (AttributeModifierIdFix), the trial spawners that have a name
now (TrialSpawnerConfigInRegistryFix).

And it holds the port to the jar: every fix that DataFixers registers behind FROM is in PORTED or, with the reason, in PASSED_OVER, and
the bytecode of what is ported has DIGEST. A new version of the game stops `generate` here, and says which fix is new.
"""
from __future__ import annotations

import hashlib
import re

import mcgen
import pseudo
from mcgen import die

FROM = 1948                      # 1.14: older templates are not told apart
_FIX = "net.minecraft.util.datafix.fixes."
_SCHEMA = "net.minecraft.util.datafix.schemas."

PORTED = """
OminousBannerRenameFix OminousBannerBlockEntityRenameFix VillagerRebuildLevelAndXpFix ZombieVillagerRebuildXpFix RemoveGolemGossipFix
ItemRenameFix LegacyBlockRenameFix FurnaceRecipeFix WallPropertyFix MemoryExpiryDataFix EntityZombifiedPiglinRenameFix
EntityProjectileOwnerFix NamedEntityConvertUncheckedFix EntityUUIDFix BlockEntityUUIDFix ItemStackUUIDFix GossipUUIDFix
JigsawPropertiesFix LegacyJigsawRotationFix AttributesRenameLegacy StriderGravityFix RedstoneWireConnectionsFix VillagerFollowRangeFix
EntityShulkerRotationFix CauldronRenameFix AbstractArrowPickupFix SpawnerDataFix EntityVariantFix EntityFieldsRenameFix
EntityGoatMissingStateFix GoatHornIdFix FilteredBooksFix FilteredSignsFix VariantRenameFix ItemStackSpawnEggFix EffectDurationFix
BlockEntityRenameFix EntityBrushableBlockFieldsRenameFix BlockEntitySignDoubleSidedEditableTextFix DecoratedPotFieldRenameFix
DropInvalidSignDataFix MobEffectIdFix PrimedTntBlockStateFixer FixProjectileStoredItem RenameEnchantmentsFix HorseBodyArmorItemFix
ChestedHorsesInventoryZeroIndexingFix FixWolfHealth BlockPosFormatAndRenamesFix BeehiveFieldRenameFix BannerPatternFormatFix
TippedArrowPotionToItemFix ParticleUnflatteningFix ItemStackComponentizationFix AreaEffectCloudPotionFix PlayerHeadBlockProfileFix
LodestoneCompassComponentFix ItemStackCustomNameToOverrideComponentFix BannerEntityCustomNameToOverrideComponentFix TrialSpawnerConfigFix
EmptyItemInVillagerTradeFix RemoveEmptyItemInBrushableBlockFix AttributeModifierIdFix JukeboxTicksSinceSongStartedFix
OminousBannerRarityFix AttributeIdPrefixFix FoodToConsumableFix TrialSpawnerConfigInRegistryFix FireResistantToDamageResistantComponentFix
BoatSplitFix LockComponentPredicateFix ContainerBlockEntityLockPredicateFix EntitySalmonSizeFix EquippableAssetRenameFix
CustomModelDataExpandFix InvalidBlockEntityLockFix InvalidLockComponentFix BlockEntityFurnaceBurnTimeFix EntityAttributeBaseValueFix
UnflattenTextComponentFix LegacyHoverEventFix TextComponentStringifiedFlagsFix TextComponentHoverAndClickEventFix DropChancesFormatFix
LegacyBlockPropertyRenameAndFix AreaEffectCloudDurationScaleFix EntitySpawnerItemVariantComponentFix SaddleEquipmentSlotFix
EquipmentFormatFix EntityFallDistanceFloatToDoubleFix ThrownPotionSplitFix TooltipDisplayComponentFix InlineBlockPosFormatFix
AddFieldFix CopperGolemWeatherStateFix TridentAnimationFix VillagerSetVillagerDataFinalized ZombieVillagerSetVillagerDataFinalized
RemoveBlockEntityTagFix RenameNameplateToNameTagFix PotDecorationsComponentUnflatteningFix PotDecorationsBlockEntityUnflatteningFix
SignsOpFlagFix BlockStateFieldNamesFix SwingAnimationComponentSplitFix ExplorerMapItemFix MapColorComponentRemovalFix
RemoveBlockTransformerComponentFix UnfilledBuriedTreasureMapFix
""".split()

_CHUNK = "chunks"
_LEVEL = "level.dat, world generation settings and what is saved beside a world"
_OPTIONS = "a client's options"
_PLAYER = "players"
_NAMES = "names of what no structure holds: recipes, advancements, biomes, statistics, points of interest"
_NONE = "changes no byte: a type of the new schema is entered, or a tag is written and read again"
PASSED_OVER = {
    **dict.fromkeys("""ChunkLightRemoveFix ChunkBiomeFix StructureReferenceCountFix BitStorageAlignFix ChunkHeightAndBiomeFix
        ChunkProtoTickListFix ChunkRenamesFix OverreachingTickFix ChunkDeleteIgnoredLightDataFix BlendingDataRemoveFromNetherEndFix
        RemapChunkStatusFix ChunkDeleteLightFix BlendingDataFix BlendingDataNoValueHeightFix MergeTerrainChunkStatusFix
        ForcePoiRebuild PoiTypeRenameFix PoiTypeRemoveFix StructuresBecomeConfiguredFix""".split(), _CHUNK),
    **dict.fromkeys("""LevelUUIDFix SavedDataUUIDFix LegacyDimensionIdFix LevelLegacyWorldGenSettingsFix WorldGenSettingsFix
        MissingDimensionFix AddFlagIfNotPresentFix SavedDataFeaturePoolElementFix WorldGenSettingsHeightAndBiomeFix
        WorldGenSettingsDisallowOldCustomWorldsFix StructureSettingsFlattenFix FeatureFlagRemoveFix LegacyDragonFightFix
        RandomSequenceSettingsFix ScoreboardDisplaySlotFix MapBannerBlockPosFormatFix ForcedChunkToTicketFix RaidRenamesDataFix
        ChunkTicketUnpackPosFix LegacyWorldBorderFix WorldSpawnDataFix WorldBorderWarningTimeFix GameRuleRegistryFix DayTimeToClockFix
        LevelDatDifficultyFix LevelDatToSavedDataPreparationFix ResourcePackLocationFileFix DimensionStorageFileFix PlayerStorageFileFix
        LevelDatToSavedDataFileFix RemoveObsoleteFilesFileFix GeneratedStructuresRenameFileFix
        ReenableSpectatorsGenerateChunksInHardcoreWorldsFileFix""".split(), _LEVEL),
    **dict.fromkeys("""OptionsFancyGraphicsToGraphicsModeFix OptionsRenameFieldFix OptionsProgrammerArtFix OptionsAmbientOcclusionFix
        OptionsAccessibilityOnboardFix OptionsMenuBlurrinessFix OptionsGraphicsModeSplitFix OptionsSetGraphicsPresetToCustomFix
        OptionsMusicToastFix OptionsForceDefaultGraphicsApiFix DebugProfileOverlayReferenceFix DebugProfileLookingAtSplitFix
        DebugProfileRenameEntryFix""".split(), _OPTIONS),
    **dict.fromkeys("PlayerUUIDFix PlayerEquipmentFix PlayerRespawnDataFix EmptyItemInHotbarFix".split(), _PLAYER),
    # (NamespacedTypeRenameFix is a class for many: of game events, which a sculk sensor holds, it is ported.)
    **dict.fromkeys("NamespacedTypeRenameFix AdvancementsRenameFix StatsRenameFix CriteriaRenameFix".split(), _NAMES),
    **dict.fromkeys("AddNewChoices WriteAndReadFix ProjectileStoredWeaponFix".split(), _NONE),
}
# What the classes of PORTED, those they are made of and the schemas behind FROM are, as bytecode.
HELPERS = """AbstractUUIDFix NamedEntityFix NamedEntityWriteReadFix ItemStackTagFix ItemStackTagRemainderFix DataComponentRemainderFix
LegacyAbstractBlockPropertyFix SimplestEntityRenameFix EntityRenameFix AttributesRenameFix ItemStackComponentizationFix$ItemStackData
EntitySpawnerItemVariantComponentFix$Fixer TrialSpawnerConfigInRegistryFix$VanillaTrialChambers NamespacedTypeRenameFix""".split()
DIGEST = "1d468208789f"


def registered(version: str) -> list[tuple[int, int, str]]:
    """(version, sub-version, class) of every fix behind FROM, in the order DataFixers.addFixers has them."""
    text = mcgen.javap_text(version, mcgen.JAVAP_CODE, ["net.minecraft.util.datafix.DataFixers"])
    text = re.sub(r"\b([a-z](?:load|store))_w ", r"\1   ", text)    # ("aload_w 256": more locals than a byte counts)
    out: list[tuple[int, int, str]] = []
    at = (0, 0)
    for line in pseudo.pseudo(text, r"void addFixers\(", fields=False).splitlines():
        if m := re.search(r"\.addSchema\((?:[a-zA-Z]\w*, )?(\d+)(?:, (\d+))?, ", line):
            at = (int(m.group(1)), int(m.group(2) or 0))
        elif m := re.search(r"\.addFixer\((?:new )?(\w+)", line):
            if at > (FROM - 1, 99):
                out.append((*at, m.group(1)))
    if len(out) < 250:
        die(f"DataFixers.addFixers: only {len(out)} fixes behind {FROM} - it is not written as gen_upgrade reads it")
    return out


# Fixes that are a rule for each of several types: the step of each (schema.hpp, Ref).
SEVERAL = {
    "LegacyBlockRenameFix": ("kBlockName", "kBlockState", "kFlatState"),
    "AttributesRenameLegacy": ("kItem", "kEntity"),
    "EffectDurationFix": ("kEntity", "kItem"),
    "MobEffectIdFix": ("kBlockEntity", "kEntity", "kItem"),
    "BlockPosFormatAndRenamesFix": ("kEntity", "kBlockEntity", "kItem"),
    "AttributeModifierIdFix": ("kItem", "kEntity"),
    "OminousBannerRarityFix": ("kBlockEntity", "kItem"),
    "AttributeIdPrefixFix": ("kComponents", "kEntity"),
    "RenameNameplateToNameTagFix": ("kComponents", "kEntity"),
    "RemoveBlockEntityTagFix": ("kItem", "kEntity"),     # (and a template's blocks: upgrade.cpp, block_entity_within)
}


def _not_in_the_chain(version: str) -> list[str]:
    """The fixes of PORTED that src/nbt/upgrade/steps.cpp has no step for at the version DataFixers registers them for."""
    chain = (mcgen.ROOT / "src/nbt/upgrade/steps.cpp").read_text()
    have = {(int(v), int(s or 0), c, ref) for v, s, ref, c in re.findall(r'key_of\((\d+)(?:, (\d+))?\),\s*Ref::(\w+),\s*"(\w+)"', chain)}
    for macro, v in re.findall(r"\b(BLOCKS|ITEMS)\((\d+),", chain):
        fix = {"BLOCKS": "LegacyBlockRenameFix", "ITEMS": "ItemRenameFix"}[macro]
        have |= {(int(v), 0, fix, ref) for ref in SEVERAL.get(fix, ("kItemName",))}
    out = []
    for v, s, c in registered(version):
        if c not in PORTED:
            continue
        at = f"{c} ({v}{f'.{s}' if s else ''})"
        out += [f"{at}, {ref}" for ref in SEVERAL.get(c, ()) if (v, s, c, ref) not in have]
        if not any(h[:3] == (v, s, c) for h in have):
            out.append(at)
    return sorted(set(out))


def _digest(version: str) -> str:
    schemas = sorted({n for n in mcgen_classes(version) if n.startswith(_SCHEMA + "V") and not n.endswith("package-info")})
    classes = [_FIX + n for n in sorted({*PORTED, *HELPERS})] + schemas
    text = mcgen.javap_text(version, ["-p", "-c", "-constants"], classes)
    text = re.sub(r"#\d+(,\s*\d+)?", "#", text)
    return hashlib.sha256("\n".join(l for l in text.splitlines() if not l.startswith("Compiled from")).encode()).hexdigest()[:12]


def mcgen_classes(version: str) -> list[str]:
    import zipfile
    with zipfile.ZipFile(mcgen.jar_for(version, client=False)) as z:
        return [n[:-6].replace("/", ".") for n in z.namelist() if n.startswith("net/minecraft/util/datafix/") and n.endswith(".class")]


def _static(version: str, cls: str, method: str) -> str:
    text = mcgen.with_strings(mcgen.javap_text(version, mcgen.JAVAP_CODE, [cls]), version, False)
    return pseudo.pseudo(text, method, fields=False)


def _pairs(name: str, what: str, rows: list[tuple[str, str]]) -> str:
    rows = sorted(dict(rows).items())
    body = "\n".join(f'    {{"{a}", "{b}"}},' for a, b in rows)
    return f"// {what}\ninline constexpr Pair {name}[{len(rows)}] = {{\n{body}\n}};\n"


def emit(hdr: str, version: str) -> str:
    unknown = sorted({f"{c} ({v}{f'.{s}' if s else ''})" for v, s, c in registered(version) if c not in PORTED and c not in PASSED_OVER})
    if unknown:
        die("the jar has data fixes that src/nbt/upgrade does not know - read each, port it or pass it over (docs/conventions/old-versions.md), "
            "and enter it in gen_upgrade.PORTED or PASSED_OVER:\n    " + "\n    ".join(unknown))
    if missing := _not_in_the_chain(version):
        die("src/nbt/upgrade/steps.cpp has no step for fixes that gen_upgrade.PORTED says are ported:\n    " + "\n    ".join(missing))
    if (now := _digest(version)) != DIGEST:
        die(f'the data fixes are other than src/nbt/upgrade was written against - read them again, then gen_upgrade.DIGEST = "{now}"')

    put = re.compile(r'\.put\("(minecraft:[a-z_/]+)", "(minecraft:[a-z_/]+)"\)')
    blocks = [p for l in _static(version, _SCHEMA + "V704", r"lambda\$static").splitlines() for p in put.findall(l)]
    entities = put.findall(_static(version, _SCHEMA + "V705", r"static \{\}"))
    ids = [(a.lower(), b) for a, b in
           re.findall(r'UUID\.fromString\("([0-9A-Fa-f-]{36})"\), "(minecraft:[a-z_/.]+)"\)', _static(version, _FIX + "AttributeModifierIdFix", r"static \{\}"))]
    named = re.findall(r'"([A-Z][A-Za-z -]+)", "(minecraft:[a-z_/.]+)"', _static(version, _FIX + "AttributeModifierIdFix", r"static \{\}"))
    trials = re.findall(r'withDefaultNamespace\("([a-z_/]+)"\), ("(?:[^"\\]|\\.)*"), ("(?:[^"\\]|\\.)*")\)',
                        _static(version, _FIX + "TrialSpawnerConfigInRegistryFix$VanillaTrialChambers", r"static \{\}"))
    if len(blocks) < 100 or len(entities) < 100 or len(ids) < 20 or len(named) != 5 or len(trials) < 9:
        die(f"the tables of the data fixes are not written as gen_upgrade reads them: {len(blocks)} block entities, {len(entities)} entities, "
            f"{len(ids)} and {len(named)} modifiers, {len(trials)} trial spawners")
    rows = "\n".join(f'    {{"minecraft:{n}", {a}, {b}}},' for n, a, b in trials)
    return hdr + f"""// What the data fixes of the jar have as tables, for src/nbt/upgrade (tools/mcgen/gen_upgrade.py). Each sorted by its first name.
#pragma once

#include <string_view>

namespace proto::gen::upgrade {{

struct Pair {{
    std::string_view from, to;
}};

{_pairs("kBlockEntityOfItem", "V704.ITEM_TO_BLOCKENTITY: whose an item's BlockEntityTag is.", blocks)}
{_pairs("kEntityOfItem", "V705.ITEM_TO_ENTITY: whose an item's EntityTag is, where it does not say.", entities)}
{_pairs("kModifierOfUuid", "AttributeModifierIdFix.ID_MAP", ids)}
{_pairs("kModifierOfName", "...NAME_MAP", named)}
// TrialSpawnerConfigInRegistryFix.VanillaTrialChambers: a config's name, and what a spawner had written out for it - as it is, and
// what of it is other when it is ominous.
struct Trial {{
    std::string_view name, normal, ominous;
}};
inline constexpr Trial kTrials[{len(trials)}] = {{
{rows}
}};

}}  // namespace proto::gen::upgrade
"""
