// SPDX-License-Identifier: GPL-3.0-or-later
// The structures whose pieces are structure templates (TemplateStructurePiece of the 26.3 jar): the
// igloo, shipwrecks, ocean ruins and ruined portals - IglooStructure / IglooPieces, ShipwreckStructure
// / ShipwreckPieces, OceanRuinStructure / OceanRuinPieces, RuinedPortalStructure / RuinedPortalPiece.
//
// A piece of these is a template, where it lies and how it is turned. Placing it places the part
// of the template that is in the chunk (worldgen/template.hpp) - most at a height the chunk finds
// for it there and then - and then does what the template's markers ask for: a chest's loot, a
// drowned. A ruined portal is the exception to "the part that is in the chunk": all of it is set
// from the one chunk its middle lies in, with the netherrack around it.
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <string>

#include "worldgen/material.hpp"
#include "worldgen/placing.hpp"
#include "worldgen/template.hpp"

namespace worldgen {

namespace {

namespace piece = ft::piece;
namespace tp = st::templates;

// Piece::own of a TemplateStructurePiece: its template (tpl::kTemplates), how it is turned
// (Rotation), where it lies (templatePosition), and three numbers of its class.
enum : u32 { kTemplate, kRotation, kAtX, kAtY, kAtZ, kOwnA, kOwnB, kOwnC };
// A shipwreck's: heightAdjusted. An ocean ruin's: its integrity (a float's bits), and isLarge. A
// ruined portal's: its mirror, its setup (st::kPortalSetups), and what it found out as it started.
enum : u32 { kHeightAdjusted = kOwnA, kIntegrity = kOwnA, kLarge = kOwnB, kMirror = kOwnA, kSetup = kOwnB, kPortalFlags = kOwnC };
enum : i32 { kPortalCold = 1, kPortalAirPocket = 2 };
// An end city's: whether the air of its template is set (overwrite).
enum : u32 { kOverwrite = kOwnA };

Pos triple(const i32 (&v)[3]) { return {v[0], v[1], v[2]}; }
Pos at_of(const Piece& piece) { return {piece.own[kAtX], piece.own[kAtY], piece.own[kAtZ]}; }

// TemplateStructurePiece: the box is the template's, as it is turned and where it lies.
Piece template_piece(PieceType type, u32 tmpl, Pos at, const TemplateSettings& s) {
    Piece p{};
    p.box = template_box(tmpl, at, s.rotation, s.pivot, s.mirror);
    p.type = static_cast<u8>(type);
    p.orientation = kNorth;
    p.own[kTemplate] = static_cast<i32>(tmpl);
    p.own[kRotation] = static_cast<i32>(s.rotation);
    p.own[kAtX] = at.x, p.own[kAtY] = at.y, p.own[kAtZ] = at.z;
    return p;
}

void add_start(StartContext& ctx, u32 structure, const PieceList& list) {
    const Box box = list.box();
    const Box around = st::kStructures[structure].adaptation == st::Adaptation::kNone ? box : box.inflated(12);
    ctx.out.add(ctx.cx, ctx.cz, structure, static_cast<u32>(list.pieces.size()), around, list.pieces.data(),
                list.pieces.size() * sizeof(Piece));
}

// Structure.onTopOfChunkCenter, and the biome of the place it names: false where the structure does not start.
bool on_top_of_chunk_centre(StartContext& ctx, u32 structure, u8 heightmap) {
    const u64* biomes = ctx.placements.biomes(structure);
    if (!could_exist_on_chunk_centre(ctx, biomes)) return false;
    const i32 x = ctx.cx * 16 + 8, z = ctx.cz * 16 + 8;
    return valid_biome(ctx, biomes, x, first_occupied(ctx, x, z, heightmap), z);
}

// TemplateStructurePiece.postProcess: the part of the template that lies in the chunk; then its
// markers, each handed to `marker` (handleDataMarker), and its jigsaws made what they name.
template <class Marker>
void place_template(Placing& p, u32 tmpl, Pos at, TemplateSettings& s, Marker&& marker) {
    s.boxed = true;
    s.box = p.chunk;
    p.box = template_box(tmpl, at, s.rotation, s.pivot, s.mirror);
    TemplatePlacer placer(p.region, p.work);
    if (!placer.place(tmpl, at, s, p.random, 2)) return;
    placer.markers(tmpl, at, s, marker);
    placer.replace_jigsaws(tmpl, at, s);
}

// RandomizableContainer.setBlockEntityLootTable: the chest there - if there is one - names its
// loot from now on, and the seed that is drawn for it.
void loot_into_chest(Placing& p, Pos at, std::string_view loot) {
    Region& region = p.region;
    if (!is_block(region.block(at.x, at.y, at.z), ps::kChest)) {
        if (region.block_entity(at.x, at.y, at.z)) {
            trace_unported("loot for a container of the state", region.block(at.x, at.y, at.z));
            region.note_unported_shapes(1);  // (another container: none of the game's templates has one there)
        }
        return;
    }
    if (!region.block_entity(at.x, at.y, at.z)) return;
    set_chest_loot(region, at, loot, p.random.next_long());
}

// ---------------------------------------------------------------------------- the igloo

// (Which of an igloo's three templates one is: the igloo, the ladder, the laboratory.)
u32 igloo_part(u32 tmpl) { return tmpl == tp::kIglooTop ? 0 : tmpl == tp::kIglooMiddle ? 1 : 2; }

// IglooPiece.makeSettings
TemplateSettings igloo_settings(u32 rotation, u32 part) {
    TemplateSettings s;
    s.rotation = rotation;
    s.pivot = triple(st::kIglooPivots[part]);
    s.add(piece::kIgnoreStructureBlock);
    s.waterlog = false;  // LiquidSettings.IGNORE_WATERLOGGING
    return s;
}

// IglooPiece.postProcess: every piece as far up or down as the ground at the igloo's door is from
// where it was planned - asked anew in every chunk; and under the igloo itself, snow where there is
// no way down.
void place_igloo(Placing& p, const Piece& piece) {
    Region& region = p.region;
    const u32 tmpl = static_cast<u32>(piece.own[kTemplate]), part = igloo_part(tmpl);
    TemplateSettings s = igloo_settings(static_cast<u32>(piece.own[kRotation]), part);
    Pos at = at_of(piece);
    const Pos door =
        transform(Pos{3 - st::kIglooOffsets[part][0], 0, -st::kIglooOffsets[part][2]}, s.mirror, s.rotation, s.pivot);
    const i32 height = region.height(hm::kWorldSurfaceWg, at.x + door.x, at.z + door.z);
    at.y += height - 90 - 1;
    place_template(p, tmpl, at, s, [&](Pos marker, std::string_view word) {
        if (word != "chest") return;
        region.set_block(marker.x, marker.y, marker.z, ps::kAir, 3);
        const Pos below{marker.x, marker.y - 1, marker.z};
        if (is_block(region.block(below.x, below.y, below.z), ps::kChest) && region.block_entity(below.x, below.y, below.z))
            set_chest_loot(region, below, st::loot::kIglooChest, p.random.next_long());
    });
    if (part != 0) return;
    const Pos hatch = transform(Pos{3, 0, 5}, s.mirror, s.rotation, s.pivot);
    const Pos trap{at.x + hatch.x, at.y + hatch.y, at.z + hatch.z};
    const u16 below = region.block(trap.x, trap.y - 1, trap.z);
    if (!world::is_air(below) && !is_block(below, ps::kLadder)) region.set_block(trap.x, trap.y, trap.z, ps::kSnowBlock, 3);
}

// ---------------------------------------------------------------------------- shipwrecks

// ShipwreckPiece.makeSettings
TemplateSettings shipwreck_settings(u32 rotation) {
    TemplateSettings s;
    s.rotation = rotation;
    s.pivot = triple(st::kShipwreckPivot);
    s.add(piece::kIgnoreStructureAndAir);
    return s;
}

// ShipwreckPiece.isTooBigToFitInWorldGenRegion. (None of the game's wrecks is.)
bool too_big(u32 tmpl) {
    const Pos size = template_size(tmpl);
    return size.x > 32 || size.y > 32;
}

// ShipwreckPiece.postProcess: a wreck comes to lie at the mean height of the ground under its
// template - a beached one sunk into the lowest of it by half its height and a little more, which
// the chunk it is first placed in draws. What that chunk found is the piece's from then on.
void place_shipwreck(Placing& p, const Piece& piece, bool beached, const world::GenNote& key) {
    Region& region = p.region;
    const u32 tmpl = static_cast<u32>(piece.own[kTemplate]);
    TemplateSettings s = shipwreck_settings(static_cast<u32>(piece.own[kRotation]));
    Pos at = at_of(piece);
    if (!piece.own[kHeightAdjusted] && !too_big(tmpl)) {
        const i32 cx0 = piece.box.x0 >> 4, cz0 = piece.box.z0 >> 4, cx1 = piece.box.x1 >> 4, cz1 = piece.box.z1 >> 4;
        if (const world::GenNote* known = region.latest_note(key, cx0, cz0, cx1, cz1)) {
            at.y = known->words[0];
        } else {
            const Pos size = template_size(tmpl);
            const u32 type = beached ? hm::kWorldSurfaceWg : hm::kOceanFloorWg;
            i32 lowest = region.min_y() + region.world_height(), mean = 0;
            if (size.x * size.z == 0) {
                mean = region.height(type, at.x, at.z);
            } else {
                for (i32 z = at.z; z < at.z + size.z; ++z)
                    for (i32 x = at.x; x < at.x + size.x; ++x) {
                        const i32 height = region.height(type, x, z);
                        mean += height;
                        lowest = std::min(lowest, height);
                    }
                mean /= size.x * size.z;
            }
            // (calculateBeachedPosition)
            at.y = beached ? lowest - size.y / 2 - p.random.next_int(3) : mean;
            world::GenNote note = key;
            note.seq = 1;
            note.words[0] = at.y;
            region.put_note(note, cx0, cz0, cx1, cz1);
        }
    }
    place_template(p, tmpl, at, s, [&](Pos marker, std::string_view word) {
        for (const st::MarkerLoot& named : st::kShipwreckLoot)
            if (named.marker == word) loot_into_chest(p, {marker.x, marker.y - 1, marker.z}, named.loot);
    });
}

// ---------------------------------------------------------------------------- ocean ruins

// OceanRuinPiece.makeSettings
TemplateSettings ocean_ruin_settings(u32 rotation, float integrity, bool cold) {
    TemplateSettings s;
    s.rotation = rotation;
    s.add(ft::Processor{ft::ProcessorOp::kBlockRot, integrity, 0, 0, 0});
    s.add(piece::kIgnoreStructureAndAir);
    s.add(cold ? piece::kColdRuinGravel : piece::kWarmRuinSand);
    return s;
}

// A drowned that an ocean ruin's marker makes (EntityType.create, setPersistenceRequired, snapTo the
// block's middle, finalizeSpawn), as the tag it is to be made of - and what making it draws from the
// region's source, which is the mob's whole finalizeSpawn (Mob, Zombie, Drowned): whether it picks
// things up, is a baby, breaks doors, what it holds. One with a trident may come riding a zombie
// nautilus; then the nautilus is what the chunk gets, with its rider.
//
// As in a world that is young and not peaceful: a peaceful world makes no drowned at all, and draws
// nothing; and the chances that go by how hard the place is are none (DifficultyInstance's special
// multiplier is 0 until a world is old or hard).
void add_drowned(Placing& p, Pos at) {
    Region& region = p.region;
    WorldRandom& random = region.random();
    finalize_mob(random);
    random.next_float();  // (canPickUpLoot)
    const bool baby = random.next_float() < 0.05f;
    if (baby) {
        // A baby may ride a chicken: one that is near - none is, in a chunk in the making - or a new one.
        if (!(static_cast<double>(random.next_float()) < 0.05) && static_cast<double>(random.next_float()) < 0.05) {
            trace_unported("a chicken jockey at x", static_cast<u32>(at.x));
            region.note_unported_shapes(1);  // (a chicken jockey: one drowned in four hundred; the chicken is not made)
        }
    }
    random.next_float();  // (canBreakDoors)
    // Drowned.populateDefaultEquipmentSlots, and the chance that what it holds is enchanted.
    bool trident = false;
    if (static_cast<double>(random.next_float()) > 0.9) {
        trident = random.next_int(16) < 10;  // (or a fishing rod)
        random.next_float();
    }
    random.next_float();  // (a nautilus shell in the other hand)
    const bool mounted =
        trident && random.next_float() < 0.5f && !baby && !has(st::kMoreFrequentDrowned, region.biome(at.x, at.y, at.z));
    if (!mounted) {
        add_mob(region, "minecraft:drowned", at);
        return;
    }
    // ZombieNautilus.finalizeSpawn: its variant - one of one - how long until it attacks, and the mob's own.
    random.next_int(1);
    random.next_int(1201);
    finalize_mob(random);
    base::ByteBuf tag;
    nbt::Writer w(tag);
    const auto mob = [&](std::string_view id) {
        w.put_string("id", id);
        w.begin_list("Pos", nbt::kDouble, 3);
        w.put_double(static_cast<double>(at.x) + 0.5);
        w.put_double(static_cast<double>(at.y));
        w.put_double(static_cast<double>(at.z) + 0.5);
        w.begin_list("Rotation", nbt::kFloat, 2);
        w.put_float(0.0f);
        w.put_float(0.0f);
        w.put_byte("PersistenceRequired", 1);
    };
    w.root(nbt::kCompound);
    mob("minecraft:zombie_nautilus");
    w.begin_list("Passengers", nbt::kCompound, 1);
    w.begin_compound();
    mob("minecraft:drowned");
    w.end_compound();
    w.end_compound();
    region.add_entity(at.x, at.z, {tag.data, tag.len});
}

// OceanRuinPiece.postProcess: on the sea's floor under its corner - or, where the floor falls away
// under much of it, on the lowest of it - asked anew in every chunk.
void place_ocean_ruin(Placing& p, const Piece& piece, bool cold) {
    Region& region = p.region;
    const u32 tmpl = static_cast<u32>(piece.own[kTemplate]), rotation = static_cast<u32>(piece.own[kRotation]);
    TemplateSettings s = ocean_ruin_settings(rotation, std::bit_cast<float>(piece.own[kIntegrity]), cold);
    Pos at = at_of(piece);
    at.y = region.height(hm::kOceanFloorWg, at.x, at.z);
    const Pos size = template_size(tmpl);
    const Pos far = transform(Pos{size.x - 1, 0, size.z - 1}, kMirrorNone, rotation, Pos{0, 0, 0});
    const Pos corner{at.x + far.x, at.y, at.z + far.z};
    // getHeight: under every column of it, down through air, water and ice to the ground.
    i32 lowest = 512, area = 0;
    const i32 top = at.y - 1;
    for (i32 z = std::min(at.z, corner.z); z <= std::max(at.z, corner.z); ++z)
        for (i32 x = std::min(at.x, corner.x); x <= std::max(at.x, corner.x); ++x) {
            i32 floor = at.y - 1;
            for (;; --floor) {
                const u16 state = region.block(x, floor, z);
                const bool open = world::is_air(state) || in_state_set(ft::kSetHoldsWater, state) || in(st::kSetIce, state);
                if (!open || floor <= region.min_y() + 1) break;
            }
            lowest = std::min(lowest, floor);
            if (floor < top - 2) ++area;
        }
    const i32 width = std::abs(at.x - corner.x);
    if (top - lowest > 2 && area > width - 2) at.y = lowest + 1;
    const bool large = piece.own[kLarge] != 0;
    place_template(p, tmpl, at, s, [&](Pos marker, std::string_view word) {
        if (word == "chest") {
            const bool wet = in_state_set(ft::kSetHoldsWater, region.block(marker.x, marker.y, marker.z));
            region.set_block(marker.x, marker.y, marker.z, wet ? ps::kChestWaterlogged : ps::kChest, 2);
            if (region.block_entity(marker.x, marker.y, marker.z))
                set_chest_loot(region, marker, large ? st::loot::kUnderwaterRuinBig : st::loot::kUnderwaterRuinSmall,
                               p.random.next_long());
        } else if (word == "drowned") {
            add_drowned(p, marker);
            region.set_block(marker.x, marker.y, marker.z, marker.y > region.world().sea_level() ? ps::kAir : ps::kWater, 2);
        }
    });
}

// ---------------------------------------------------------------------------- the woodland mansion

// WoodlandMansionPiece.makeSettings
TemplateSettings mansion_settings(u32 rotation, u32 mirror) {
    TemplateSettings s;
    s.rotation = rotation;
    s.mirror = mirror;
    s.ignore_entities = true;
    s.add(piece::kIgnoreStructureBlock);
    return s;
}

// A vindicator, as add_mob has any mob, with what its class's finalizeSpawn makes of one that a structure places
// (EntitySpawnReason STRUCTURE): the iron axe in its hand (Vindicator.populateDefaultEquipmentSlots), and that it may join a raid
// (Raider). It leads nothing: that is asked of one that no structure made (PatrollingMonster.finalizeSpawn).
void add_vindicator(Region& region, Pos at) {
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.put_string("id", "minecraft:vindicator");
    w.begin_list("Pos", nbt::kDouble, 3);
    w.put_double(static_cast<double>(at.x) + 0.5);
    w.put_double(static_cast<double>(at.y));
    w.put_double(static_cast<double>(at.z) + 0.5);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(0.0f);
    w.put_float(0.0f);
    w.put_byte("PersistenceRequired", 1);
    w.put_byte("CanJoinRaid", 1);
    w.begin_compound("equipment");
    w.begin_compound("mainhand");
    w.put_string("id", "minecraft:iron_axe");
    w.put_int("count", 1);
    w.end_compound();
    w.end_compound();
    w.end_compound();
    region.add_entity(at.x, at.z, {tag.data, tag.len});
}

// WoodlandMansionPiece.handleDataMarker: a chest that looks the way the marker says - as the piece
// is turned - with the mansion's loot; or the mobs that live in the room, as the tags they are to
// be made of, each with what its finalizeSpawn draws from the region's source (Mob's own; a
// vindicator's axe, and the chance that it is enchanted - none, in a world that is young).
void mansion_marker(Placing& p, u32 rotation, Pos at, std::string_view word) {
    Region& region = p.region;
    if (word.starts_with("Chest")) {
        static constexpr i32 kClockwiseOf[6] = {kDown, kUp, kEast, kWest, kNorth, kSouth};
        static constexpr u16 kChests[6] = {
            ps::kChest, ps::kChest, ps::kChestFacingNorth, ps::kChestFacingSouth, ps::kChestFacingWest, ps::kChestFacingEast};
        u16 state = ps::kChest;
        const i32 named = word == "ChestWest"    ? kWest
                          : word == "ChestEast"  ? kEast
                          : word == "ChestSouth" ? kSouth
                          : word == "ChestNorth" ? kNorth
                                                 : -1;
        if (named >= 0) {
            i32 facing = named;
            for (u32 quarter = 0; quarter < rotation; ++quarter) facing = kClockwiseOf[facing];  // Rotation.rotate
            state = kChests[facing];
        }
        // StructurePiece.createChest, with the state it is given.
        if (!p.chunk.contains(at.x, at.y, at.z) || is_block(region.block(at.x, at.y, at.z), ps::kChest)) return;
        region.set_block(at.x, at.y, at.z, state, 2);
        if (region.block_entity(at.x, at.y, at.z)) set_chest_loot(region, at, st::loot::kWoodlandMansion, p.random.next_long());
        return;
    }
    WorldRandom& source = region.random();
    const auto mob = [&](std::string_view id) {
        add_mob(region, id, at);
        finalize_mob(source);
    };
    if (word == "Mage") {
        mob("minecraft:evoker");
    } else if (word == "Warrior") {
        add_vindicator(region, at);
        finalize_mob(source);
        source.next_float();
    } else if (word == "Group of Allays") {
        const i32 allays = source.next_int(3) + 1;
        for (i32 i = 0; i < allays; ++i) mob("minecraft:allay");
    } else {
        return;
    }
    region.set_block(at.x, at.y, at.z, ps::kAir, 2);
}

void place_mansion(Placing& p, const Piece& piece) {
    const u32 rotation = static_cast<u32>(piece.own[kRotation]);
    TemplateSettings s = mansion_settings(rotation, static_cast<u32>(piece.own[kMirror]));
    place_template(p, static_cast<u32>(piece.own[kTemplate]), at_of(piece), s,
                   [&](Pos marker, std::string_view word) { mansion_marker(p, rotation, marker, word); });
}

// ---------------------------------------------------------------------------- ruined portals

using Placement = st::PortalPlacement;

// RuinedPortalPiece.makeSettings
TemplateSettings portal_settings(const Piece& piece) {
    const st::PortalSetup& setup = st::kPortalSetups[piece.own[kSetup]];
    const bool cold = piece.own[kPortalFlags] & kPortalCold, air_pocket = piece.own[kPortalFlags] & kPortalAirPocket;
    const Pos size = template_size(static_cast<u32>(piece.own[kTemplate]));
    TemplateSettings s;
    s.rotation = static_cast<u32>(piece.own[kRotation]);
    s.mirror = static_cast<u32>(piece.own[kMirror]);
    s.pivot = {size.x / 2, 0, size.z / 2};
    s.add(air_pocket ? piece::kIgnoreStructureBlock : piece::kIgnoreStructureAndAir);
    // (The gold that is gone, what lava becomes - getLavaProcessorRule - and netherrack that is magma.)
    if (setup.placement == Placement::kOnOceanFloor)
        s.add(cold ? piece::kPortalRulesOceanCold : piece::kPortalRulesOcean);
    else
        s.add(cold ? piece::kPortalRulesCold : piece::kPortalRules);
    s.add(ft::Processor{ft::ProcessorOp::kBlockAge, setup.mossiness, 0, 0, 0});
    s.add(piece::kPortalProtected);
    s.add(piece::kLavaSubmerged);
    if (setup.replace_with_blackstone) s.add(piece::kBlackstoneReplace);
    return s;
}

u32 portal_heightmap(Placement placement) {
    return placement == Placement::kOnOceanFloor ? hm::kOceanFloorWg : hm::kWorldSurfaceWg;
}

// RuinedPortalPiece.postProcess, in the chunk the portal's middle lies in: the whole template, then
// netherrack spread around it and dripping under it, and what grows on it.
void place_portal(Placing& p, const Piece& piece) {
    Region& region = p.region;
    FeatureRandom& random = p.random;
    const st::PortalSetup& setup = st::kPortalSetups[piece.own[kSetup]];
    const bool cold = piece.own[kPortalFlags] & kPortalCold;
    const u32 tmpl = static_cast<u32>(piece.own[kTemplate]);
    TemplateSettings s = portal_settings(piece);
    const Pos at = at_of(piece);
    const Box box = template_box(tmpl, at, s.rotation, s.pivot, s.mirror);
    const Pos middle{box.x0 + (box.x1 - box.x0 + 1) / 2, box.y0 + (box.y1 - box.y0 + 1) / 2, box.z0 + (box.z1 - box.z0 + 1) / 2};
    if (!p.chunk.contains(middle.x, middle.y, middle.z)) return;
    p.chunk.take_in(box);
    place_template(p, tmpl, at, s, [](Pos, std::string_view) {});

    // canBlockBeReplacedByNetherrackOrMagma: lava too, of a portal in the nether.
    const bool lava_stays = setup.placement != Placement::kInNether;
    const auto may_replace = [&](i32 x, i32 y, i32 z) {
        const u16 state = region.block(x, y, z);
        return !(state == ps::kAir || is_block(state, ps::kObsidian) || in(st::kSetFeaturesCannotReplace, state) ||
                 (lava_stays && is_block(state, ps::kLava)));
    };
    // placeNetherrackOrMagma
    const auto place_netherrack = [&](i32 x, i32 y, i32 z) {
        if (!may_replace(x, y, z)) return;
        const bool magma = !cold && random.next_float() < 0.07f;
        region.set_block(x, y, z, magma ? ps::kMagmaBlock : ps::kNetherrack, 3);
    };
    // addNetherrackDripColumn: down from there, a block more with every draw that says so, eight at most.
    const auto drip = [&](i32 x, i32 y, i32 z) {
        place_netherrack(x, y, z);
        for (i32 left = 8; left > 0 && random.next_float() < 0.5f; --left) place_netherrack(x, --y, z);
    };
    // maybeAddLeavesAbove
    const auto leaves_above = [&](i32 x, i32 y, i32 z) {
        if (!(random.next_float() < 0.5f)) return;
        if (!is_block(region.block(x, y, z), ps::kNetherrack) || !world::is_air(region.block(x, y + 1, z))) return;
        region.set_block(x, y + 1, z, ps::kJungleLeavesPersistent, 3);
    };

    // spreadNetherrack: around the portal's middle, thinner the further out, on the ground or - of a
    // portal that is buried - no higher than the portal's foot.
    const bool on_ground = setup.placement == Placement::kOnLandSurface || setup.placement == Placement::kOnOceanFloor;
    static constexpr float kChance[14] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.9f, 0.9f, 0.8f, 0.7f, 0.6f, 0.4f, 0.2f};
    const i32 reach = 14;
    const i32 mean_width = ((box.x1 - box.x0 + 1) + (box.z1 - box.z0 + 1)) / 2;
    const i32 nearer = random.next_int(std::max(1, 8 - mean_width / 2));
    const u32 heightmap = portal_heightmap(setup.placement);
    for (i32 x = middle.x - reach; x <= middle.x + reach; ++x)
        for (i32 z = middle.z - reach; z <= middle.z + reach; ++z) {
            const i32 distance = std::max(0, std::abs(x - middle.x) + std::abs(z - middle.z) + nearer);
            if (distance >= reach) continue;
            if (!(random.next_double() < static_cast<double>(kChance[distance]))) continue;
            const i32 surface = region.height(heightmap, x, z) - 1;
            const i32 y = on_ground ? surface : std::min(box.y0, surface);
            if (std::abs(y - box.y0) > 3) continue;
            if (!may_replace(x, y, z)) continue;
            place_netherrack(x, y, z);
            if (setup.overgrown) leaves_above(x, y, z);
            drip(x, y - 1, z);
        }
    // addNetherrackDripColumnsBelowPortal
    for (i32 x = box.x0 + 1; x < box.x1; ++x)
        for (i32 z = box.z0 + 1; z < box.z1; ++z)
            if (is_block(region.block(x, box.y0, z), ps::kNetherrack)) drip(x, box.y0 - 1, z);
    if (!setup.vines && !setup.overgrown) return;
    // (BlockPos.betweenClosed: x by x, then up, then z by z.)
    static constexpr i32 kHorizontal[4] = {kNorth, kEast, kSouth, kWest};
    static constexpr u16 kVineOn[6] = {
        0, 0, ps::kVineNorthTrue, ps::kVineSouthTrue, ps::kVineWestTrue, ps::kVineEastTrue};  // VineBlock.getPropertyForFace
    for (i32 z = box.z0; z <= box.z1; ++z)
        for (i32 y = box.y0; y <= box.y1; ++y)
            for (i32 x = box.x0; x <= box.x1; ++x) {
                if (setup.vines) {
                    // maybeAddVines: on a side drawn at random, where that side is whole and open.
                    const u16 state = region.block(x, y, z);
                    if (!world::is_air(state) && !is_block(state, ps::kVine)) {
                        const u32 d = static_cast<u32>(kHorizontal[random.next_int(4)]);
                        const i32 nx = x + world::kStepX[d], nz = z + world::kStepZ[d];
                        if (world::is_air(region.block(nx, y, nz)) && in_state_set(ft::kSetCollisionFaceFull[d], state))
                            region.set_block(nx, y, nz, kVineOn[world::opposite(d)], 3);
                    }
                }
                if (setup.overgrown) leaves_above(x, y, z);
            }
}

}  // namespace

// ---------------------------------------------------------------------------- the nether's fossils

// NetherFossilPiece.makeSettings
TemplateSettings fossil_settings(u32 rotation) {
    TemplateSettings s;
    s.rotation = rotation;
    s.add(piece::kIgnoreStructureAndAir);
    return s;
}

// NetherFossilPiece.postProcess: the whole fossil, from every chunk it lies in; and beside half of
// them a dried ghast, at a place drawn from the fossil's own (placeDriedGhast).
void place_nether_fossil(Placing& p, const Piece& piece) {
    Region& region = p.region;
    const u32 tmpl = static_cast<u32>(piece.own[kTemplate]);
    TemplateSettings s = fossil_settings(static_cast<u32>(piece.own[kRotation]));
    const Pos at = at_of(piece);
    const Box fossil = template_box(tmpl, at, s.rotation, s.pivot, s.mirror);
    p.chunk.take_in(fossil);
    place_template(p, tmpl, at, s, [](Pos, std::string_view) {});
    const i32 span_x = fossil.x1 - fossil.x0 + 1, span_y = fossil.y1 - fossil.y0 + 1, span_z = fossil.z1 - fossil.z0 + 1;
    // (RandomSource.createThreadLocalInstance(seed).forkPositional().at(the box's middle))
    LegacyRandom random = LegacyRandom(region.world().seed())
                              .fork_positional()
                              .at(fossil.x0 + span_x / 2, fossil.y0 + span_y / 2, fossil.z0 + span_z / 2);
    if (!(random.next_float() < 0.5f)) return;
    const i32 x = fossil.x0 + random.next_int(span_x);
    const i32 y = fossil.y0;
    const i32 z = fossil.z0 + random.next_int(span_z);
    if (!world::is_air(region.block(x, y, z)) || !p.chunk.contains(x, y, z)) return;
    const u32 turn = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    region.set_block(x, y, z, turned_state(ps::kDriedGhast, 0, turn), 2);
}

// ---------------------------------------------------------------------------- the end city

namespace {

// EndCityPiece.makeSettings: air is set where the piece overwrites, and kept where it does not.
TemplateSettings end_city_settings(u32 rotation, bool overwrite) {
    TemplateSettings s;
    s.ignore_entities = true;
    s.add(overwrite ? piece::kIgnoreStructureBlock : piece::kIgnoreStructureAndAir);
    s.rotation = rotation;
    return s;
}

// What an end city's marker makes: an entity, as the tag it is to be made of - what it is, where,
// and how it is turned.
void begin_entity(nbt::Writer& w, std::string_view id, double x, double y, double z, float yaw) {
    w.root(nbt::kCompound);
    w.put_string("id", id);
    w.begin_list("Pos", nbt::kDouble, 3);
    w.put_double(x);
    w.put_double(y);
    w.put_double(z);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(yaw);
    w.put_float(0.0f);
}

// EndCityPiece.handleDataMarker: the city's loot in the chest under a "Chest"; where the marker is
// in the chunk (and the world), a shulker for a "Sentry" - made, put in the middle of the block and
// no more: no finalizeSpawn, so nothing is drawn - or for an "Elytra" an item frame with one, on
// the wall the piece's turn makes of the south.
void end_city_marker(Placing& p, u32 rotation, Pos at, std::string_view word) {
    Region& region = p.region;
    if (word.starts_with("Chest")) {
        if (p.chunk.contains(at.x, at.y - 1, at.z)) loot_into_chest(p, {at.x, at.y - 1, at.z}, st::loot::kEndCityTreasure);
        return;
    }
    // (Level.isInSpawnableBounds: within the world's border of thirty million, and twenty million up and down)
    const bool spawnable =
        at.y >= -20000000 && at.y < 20000000 && at.x >= -30000000 && at.x < 30000000 && at.z >= -30000000 && at.z < 30000000;
    if (!p.chunk.contains(at.x, at.y, at.z) || !spawnable) return;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    if (word.starts_with("Sentry")) {
        // (Shulker.setPos: to the middle of the block, at its foot)
        begin_entity(w, "minecraft:shulker", at.x + 0.5, at.y, at.z + 0.5, 0.0f);
    } else if (word.starts_with("Elytra")) {
        // new ItemFrame(level, position, rotation.rotate(SOUTH)): HangingEntity.recalculateBoundingBox puts it
        // in the middle of its box, a sixteenth thick against the wall behind it (ItemFrame.createBoundingBox),
        // looking the way it faces (setDirection: yaw by Direction.get2DDataValue - which is the rotation's
        // number, from the south).
        static constexpr i32 kStepX[4] = {0, -1, 0, 1}, kStepZ[4] = {1, 0, -1, 0};  // south, west, north, east
        static constexpr u8 kFacing[4] = {kSouth, kWest, kNorth, kEast};
        const double x = at.x + 0.5 + -0.46875 * kStepX[rotation], z = at.z + 0.5 + -0.46875 * kStepZ[rotation];
        begin_entity(w, "minecraft:item_frame", x, at.y + 0.5, z, static_cast<float>(rotation * 90));
        const i32 block_pos[3] = {at.x, at.y, at.z};
        w.put_int_array("block_pos", block_pos);
        w.begin_compound("Item");
        w.put_string("id", "minecraft:elytra");
        w.put_int("count", 1);
        w.end_compound();
        w.put_byte("ItemRotation", 0);
        w.put_float("ItemDropChance", 1.0f);
        w.put_byte("Facing", static_cast<i8>(kFacing[rotation]));
        w.put_byte("Invisible", 0);
        w.put_byte("Fixed", 0);
    } else {
        return;
    }
    w.end_compound();
    region.add_entity(at.x, at.z, {tag.data, tag.len});
}

void place_end_city(Placing& p, const Piece& piece) {
    const u32 rotation = static_cast<u32>(piece.own[kRotation]);
    TemplateSettings s = end_city_settings(rotation, piece.own[kOverwrite] != 0);
    place_template(p, static_cast<u32>(piece.own[kTemplate]), at_of(piece), s,
                   [&](Pos marker, std::string_view word) { end_city_marker(p, rotation, marker, word); });
}

}  // namespace

// ---------------------------------------------------------------------------- how they start

// NetherFossilStructure.findGenerationPoint and NetherFossilPieces.addPieces: from a height drawn
// in the chunk's column down to the first air over something to lie on - above the sea of lava,
// or there is none - one of the fossils, turned one of four ways.
bool start_nether_fossil(StartContext& ctx, u32 structure, StartRandom& random) {
    const st::FossilHeight& height = st::kFossilHeights[st::kStructures[structure].param];
    const settings::Preset& preset = ctx.world.preset();
    const i32 x = ctx.cx * 16 + random.next_int(16);
    const i32 z = ctx.cz * 16 + random.next_int(16);
    const i32 sea = ctx.world.sea_level();
    // UniformHeight.sample (Mth.randomBetweenInclusive; an empty range gives its lower end).
    const i32 low = resolve(static_cast<ft::Anchor>(height.min_anchor), height.min, preset);
    const i32 high = resolve(static_cast<ft::Anchor>(height.max_anchor), height.max, preset);
    i32 y = low <= high ? low + random.next_int(high - low + 1) : low;
    u16 column[Terrain::kMaxSections * 16];
    base_column(ctx.world, ctx.column, x, z, column);
    // NoiseColumn.getBlock: air outside of it.
    const auto at = [&](i32 block_y) -> u16 {
        const i32 i = block_y - ctx.world.min_y();
        return i >= 0 && i < ctx.world.height() ? column[i] : ps::kAir;
    };
    while (y > sea) {
        const u16 current = at(y);
        --y;
        const u16 below = at(y);
        if (world::is_air(current) && (is_block(below, ps::kSoulSand) || in_state_set(ft::kSetSturdy[kUp], below))) break;
    }
    if (y <= sea) return false;
    if (!valid_biome(ctx, ctx.placements.biomes(structure), x, y, z)) return false;
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    const u32 tmpl = tp::kNetherFossils[random.next_int(static_cast<i32>(std::size(tp::kNetherFossils)))];
    PieceList list;
    list.pieces.push_back(template_piece(PieceType::kNetherFossil, tmpl, {x, y, z}, fossil_settings(rotation)));
    add_start(ctx, structure, list);
    return true;
}

// IglooStructure.findGenerationPoint and IglooPieces.addPieces: the igloo at the chunk's corner, and
// under half of them a ladder of so many pieces down to a laboratory.
bool start_igloo(StartContext& ctx, u32 structure, StartRandom& random) {
    if (!on_top_of_chunk_centre(ctx, structure, wg::kWorldSurfaceWg)) return false;
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    PieceList list;
    const u32 templates[3] = {tp::kIglooTop, tp::kIglooMiddle, tp::kIglooBottom};
    const auto add = [&](u32 part, i32 depth) {
        const Pos at{ctx.cx * 16 + st::kIglooOffsets[part][0], 90 + st::kIglooOffsets[part][1] - depth,
                     ctx.cz * 16 + st::kIglooOffsets[part][2]};
        list.pieces.push_back(template_piece(PieceType::kIgloo, templates[part], at, igloo_settings(rotation, part)));
    };
    if (random.next_double() < 0.5) {
        const i32 depth = random.next_int(8) + 4;
        add(2, depth * 3);
        for (i32 i = 0; i < depth - 1; ++i) add(1, i * 3);
    }
    add(0, 0);
    add_start(ctx, structure, list);
    return true;
}

// ShipwreckStructure.findGenerationPoint and ShipwreckPieces.addRandomPiece: one of the wrecks of
// its kind - the beached ones are fewer - turned one of four ways.
bool start_shipwreck(StartContext& ctx, u32 structure, StartRandom& random) {
    const bool beached = st::kStructures[structure].param != 0;
    if (!on_top_of_chunk_centre(ctx, structure, beached ? wg::kWorldSurfaceWg : wg::kOceanFloorWg)) return false;
    const u32 rotation = static_cast<u32>(random.next_int(4));
    const u32 tmpl = beached ? tp::kShipwreckBeached[random.next_int(static_cast<i32>(std::size(tp::kShipwreckBeached)))]
                             : tp::kShipwreckOcean[random.next_int(static_cast<i32>(std::size(tp::kShipwreckOcean)))];
    Piece piece = template_piece(PieceType::kShipwreckPiece, tmpl, {ctx.cx * 16, 90, ctx.cz * 16}, shipwreck_settings(rotation));
    if (too_big(tmpl)) {
        // (A wreck too wide for the chunks a chunk is decorated with has its height from the terrain's
        // columns, as it starts: Structure.getLowestY, getMeanFirstOccupiedHeight.)
        const Box& b = piece.box;
        const i32 sx = b.x1 - b.x0 + 1, sz = b.z1 - b.z0 + 1;
        const i32 h0 = first_occupied(ctx, b.x0, b.z0, wg::kWorldSurfaceWg);
        const i32 h1 = first_occupied(ctx, b.x0, b.z0 + sz, wg::kWorldSurfaceWg);
        const i32 h2 = first_occupied(ctx, b.x0 + sx, b.z0, wg::kWorldSurfaceWg);
        const i32 h3 = first_occupied(ctx, b.x0 + sx, b.z0 + sz, wg::kWorldSurfaceWg);
        piece.own[kAtY] = beached ? std::min(std::min(h0, h1), std::min(h2, h3)) - template_size(tmpl).y / 2 - random.next_int(3)
                                  : (h0 + h1 + h2 + h3) / 4;
        piece.own[kHeightAdjusted] = 1;
    }
    PieceList list;
    list.pieces.push_back(piece);
    add_start(ctx, structure, list);
    return true;
}

// OceanRuinStructure.findGenerationPoint and OceanRuinPieces.addPieces: a ruin - a large one now and
// then, and around a large one, often, a cluster of small ones.
bool start_ocean_ruin(StartContext& ctx, u32 structure, StartRandom& random) {
    const st::OceanRuin& ruin = st::kOceanRuins[st::kStructures[structure].param];
    if (!on_top_of_chunk_centre(ctx, structure, wg::kOceanFloorWg)) return false;
    const Pos start{ctx.cx * 16, 90, ctx.cz * 16};
    const u32 rotation = static_cast<u32>(random.next_int(4));
    PieceList list;
    // OceanRuinPieces.addPiece: a warm ruin is one template; a cold one three laid over each other -
    // bricks, cracked bricks, mossy ones - each less whole than the one before.
    const auto add_piece = [&](Pos at, u32 turned, bool large, float integrity) {
        const auto add = [&](u32 tmpl, float whole) {
            Piece piece = template_piece(PieceType::kOceanRuin, tmpl, at, ocean_ruin_settings(turned, whole, ruin.cold));
            piece.own[kIntegrity] = std::bit_cast<i32>(whole);
            piece.own[kLarge] = large;
            list.pieces.push_back(piece);
        };
        if (!ruin.cold) {
            add(large ? tp::kBigWarmRuins[random.next_int(static_cast<i32>(std::size(tp::kBigWarmRuins)))]
                      : tp::kWarmRuins[random.next_int(static_cast<i32>(std::size(tp::kWarmRuins)))],
                integrity);
            return;
        }
        const i32 which = random.next_int(static_cast<i32>(large ? std::size(tp::kBigRuinsBrick) : std::size(tp::kRuinsBrick)));
        add(large ? tp::kBigRuinsBrick[which] : tp::kRuinsBrick[which], integrity);
        add(large ? tp::kBigRuinsCracked[which] : tp::kRuinsCracked[which], 0.7f);
        add(large ? tp::kBigRuinsMossy[which] : tp::kRuinsMossy[which], 0.5f);
    };
    const bool large = random.next_float() <= ruin.large_probability;
    add_piece(start, rotation, large, large ? 0.9f : 0.8f);
    if (large && random.next_float() <= ruin.cluster_probability) {
        // addClusterRuins: eight places around the large ruin (allPositions), of which four to eight
        // are drawn; a small ruin at each that keeps clear of the large one.
        const Pos far = transform(Pos{15, 0, 15}, kMirrorNone, rotation, Pos{0, 0, 0});
        const Pos corner{start.x + far.x, 90, start.z + far.z};
        const Box parent{std::min(start.x, corner.x), 90, std::min(start.z, corner.z),
                         std::max(start.x, corner.x), 90, std::max(start.z, corner.z)};
        const Pos origin{parent.x0, 90, parent.z0};
        const auto between = [&](i32 low, i32 high) {
            return low >= high ? low : random.next_int(high - low + 1) + low;
        };  // Mth.nextInt
        Pos places[8];
        u32 count = 0;
        const auto place = [&](i32 x_base, i32 x_low, i32 x_high, i32 z_base, i32 z_low, i32 z_high) {
            const i32 dx = x_base + between(x_low, x_high);
            const i32 dz = z_base + between(z_low, z_high);
            places[count++] = {origin.x + dx, origin.y, origin.z + dz};
        };
        place(-16, 1, 8, 16, 1, 7);
        place(-16, 1, 8, 0, 1, 7);
        place(-16, 1, 8, -16, 4, 8);
        place(0, 1, 7, 16, 1, 7);
        place(0, 1, 7, -16, 4, 6);
        place(16, 1, 7, 16, 3, 8);
        place(16, 1, 7, 0, 1, 7);
        place(16, 1, 7, -16, 4, 8);
        const i32 ruins = between(4, 8);
        for (i32 i = 0; i < ruins; ++i) {
            if (count == 0) continue;
            const u32 which = static_cast<u32>(random.next_int(static_cast<i32>(count)));
            const Pos at = places[which];
            for (u32 k = which; k + 1 < count; ++k) places[k] = places[k + 1];
            --count;
            const u32 turned = static_cast<u32>(random.next_int(4));
            const Pos reach = transform(Pos{5, 0, 6}, kMirrorNone, turned, Pos{0, 0, 0});
            const Box next{std::min(at.x, at.x + reach.x), 90, std::min(at.z, at.z + reach.z),
                           std::max(at.x, at.x + reach.x), 90, std::max(at.z, at.z + reach.z)};
            if (next.intersects(parent)) continue;
            add_piece(at, turned, false, 0.8f);
        }
    }
    add_start(ctx, structure, list);
    return true;
}

// RuinedPortalStructure.findGenerationPoint: one of the structure's setups; a portal - a giant one
// now and then - turned and perhaps mirrored; and a height that goes by the setup: on the ground,
// under it, in a mountain - and from there down to where three of its corners stand on something.
bool start_ruined_portal(StartContext& ctx, u32 structure, StartRandom& random) {
    const st::Portal& portal = st::kPortals[st::kStructures[structure].param];
    u32 chosen = portal.first;
    if (portal.count > 1) {
        float total = 0.0f;
        for (u32 i = 0; i < portal.count; ++i) total += st::kPortalSetups[portal.first + i].weight;
        float pick = random.next_float();
        for (u32 i = 0; i < portal.count; ++i) {
            pick -= st::kPortalSetups[portal.first + i].weight / total;
            chosen = portal.first + i;
            if (pick < 0.0f) break;
        }
    }
    const st::PortalSetup& setup = st::kPortalSetups[chosen];
    const bool air_pocket = setup.air_pocket_probability == 0.0f   ? false
                            : setup.air_pocket_probability == 1.0f ? true
                                                                   : random.next_float() < setup.air_pocket_probability;
    const bool giant = random.next_float() < st::kGiantPortalChance;
    const u32 tmpl = giant ? tp::kGiantPortals[random.next_int(static_cast<i32>(std::size(tp::kGiantPortals)))]
                           : tp::kPortals[random.next_int(static_cast<i32>(std::size(tp::kPortals)))];
    const u32 rotation = static_cast<u32>(random.next_int(4));
    const u32 mirror = random.next_float() < 0.5f ? kMirrorNone : kMirrorFrontBack;
    const Pos size = template_size(tmpl);
    const Pos pivot{size.x / 2, 0, size.z / 2};
    const Pos base{ctx.cx * 16, 0, ctx.cz * 16};
    const Box box = template_box(tmpl, base, rotation, pivot, mirror);
    const i32 mid_x = box.x0 + (box.x1 - box.x0 + 1) / 2, mid_z = box.z0 + (box.z1 - box.z0 + 1) / 2;
    const bool ocean = setup.placement == Placement::kOnOceanFloor;
    const u8 heightmap = ocean ? wg::kOceanFloorWg : wg::kWorldSurfaceWg;
    const i32 surface = base_height(ctx.world, ctx.column, mid_x, mid_z, heightmap) - 1;
    // findSuitableY
    const i32 span = box.y1 - box.y0 + 1, lowest = ctx.world.level_min_y() + 15;
    const auto between = [&](i32 low, i32 high) { return random.next_int(high - low + 1) + low; };  // Mth.randomBetweenInclusive
    const auto within = [&](i32 preferred, i32 most) {
        return preferred < most ? between(preferred, most) : most;
    };  // getRandomWithinInterval
    i32 y = surface;
    switch (setup.placement) {
        case Placement::kInNether:
            // (The nether's portal shares a set with the overworld's and is tried here too: it finds its
            // place as it would there, and then no biome of its own.)
            if (air_pocket)
                y = between(32, 100);
            else if (random.next_float() < 0.5f)
                y = between(27, 29);
            else
                y = between(29, 100);
            break;
        case Placement::kInMountain: y = within(70, surface - span); break;
        case Placement::kUnderground: y = within(lowest, surface - span); break;
        case Placement::kPartlyBuried: y = surface - span + between(2, 8); break;
        default: break;
    }
    static thread_local u16 columns[4][settings::kMaxLevelHeight];  // (a NoiseColumn: the generator's own height)
    base_column(ctx.world, ctx.column, box.x0, box.z0, columns[0]);
    base_column(ctx.world, ctx.column, box.x1, box.z0, columns[1]);
    base_column(ctx.world, ctx.column, box.x0, box.z1, columns[2]);
    base_column(ctx.world, ctx.column, box.x1, box.z1, columns[3]);
    for (; y > lowest; --y) {
        i32 on_ground = 0;
        for (const auto& column : columns) {
            const u32 up = static_cast<u32>(y - ctx.world.min_y());
            const u16 state = up < static_cast<u32>(ctx.world.height()) ? column[up] : world::kAir;
            on_ground += (wg::kHeightmaps[state] & heightmap) != 0;
        }
        if (on_ground >= 3) break;
    }
    const Pos origin{base.x, y, base.z};
    const u64* biomes = ctx.placements.biomes(structure);
    if (!valid_biome(ctx, biomes, origin.x, origin.y, origin.z)) return false;
    // (The pieces: is it cold there - Biome.coldEnoughToSnow of the biome the place is in?)
    const bool cold = setup.can_be_cold &&
                      !warm_enough_to_rain(static_cast<u16>(ctx.climate.biome(origin.x >> 2, origin.y >> 2, origin.z >> 2)),
                                           origin.x, origin.y, origin.z);
    Piece piece{};
    piece.own[kTemplate] = static_cast<i32>(tmpl);
    piece.own[kRotation] = static_cast<i32>(rotation);
    piece.own[kAtX] = origin.x, piece.own[kAtY] = origin.y, piece.own[kAtZ] = origin.z;
    piece.own[kMirror] = static_cast<i32>(mirror);
    piece.own[kSetup] = static_cast<i32>(chosen);
    piece.own[kPortalFlags] = (cold ? kPortalCold : 0) | (air_pocket ? kPortalAirPocket : 0);
    piece.box = template_box(tmpl, origin, rotation, pivot, mirror);
    piece.type = static_cast<u8>(PieceType::kRuinedPortal);
    piece.orientation = kNorth;
    PieceList list;
    list.pieces.push_back(piece);
    add_start(ctx, structure, list);
    return true;
}

// WoodlandMansionStructure.findGenerationPoint: seven blocks into the chunk, turned some way, on the
// lowest ground at the corners of five blocks from there - no lower than 60 - and the whole of
// it planned at once (mansion.cpp).
bool start_mansion(StartContext& ctx, u32 structure, StartRandom& random) {
    const i32 x = ctx.cx * 16 + 7, z = ctx.cz * 16 + 7;
    const u64* biomes = ctx.placements.biomes(structure);
    if (!ctx.climate.could_exist_in_column(biomes, x, z, ctx.world.level_min_y() - 1,
                                           ctx.world.level_min_y() + ctx.world.level_height() - 1))
        return false;
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    // Structure.getLowestYIn5by5Box
    const i32 dx = rotation == kClockwise90 || rotation == kClockwise180 ? -5 : 5;
    const i32 dz = rotation == kClockwise180 || rotation == kCounterclockwise90 ? -5 : 5;
    const i32 y = std::min(
        std::min(first_occupied(ctx, x, z, wg::kWorldSurfaceWg), first_occupied(ctx, x, z + dz, wg::kWorldSurfaceWg)),
        std::min(first_occupied(ctx, x + dx, z, wg::kWorldSurfaceWg), first_occupied(ctx, x + dx, z + dz, wg::kWorldSurfaceWg)));
    if (y < 60) return false;
    if (!valid_biome(ctx, biomes, x, y, z)) return false;
    std::vector<MansionPart> parts;
    generate_mansion(random, {x, y, z}, rotation, parts);
    PieceList list;
    for (const MansionPart& part : parts) {
        Piece piece =
            template_piece(PieceType::kWoodlandMansionPiece, part.tmpl, part.at, mansion_settings(part.rotation, part.mirror));
        piece.own[kMirror] = part.mirror;
        list.pieces.push_back(piece);
    }
    add_start(ctx, structure, list);
    return true;
}

// WoodlandMansionStructure.afterPlace: under every block of the mansion's lowest floor that lies
// in the chunk, cobblestone down through air and liquid to the ground.
void after_mansion(Region& region, const References::Of& of) {
    const Piece* pieces = pieces_of(*of.start, of.base);
    Box around = pieces[0].box;  // PiecesContainer.calculateBoundingBox
    for (u32 i = 1; i < of.start->pieces; ++i) around.take_in(pieces[i].box);
    const i32 x0 = region.center_x() * 16, z0 = region.center_z() * 16, floor = around.y0;
    for (i32 x = x0; x < x0 + 16; ++x)
        for (i32 z = z0; z < z0 + 16; ++z) {
            if (world::is_air(region.block(x, floor, z)) || !around.contains(x, floor, z)) continue;
            bool inside = false;  // PiecesContainer.isInsidePiece
            for (u32 i = 0; i < of.start->pieces && !inside; ++i) inside = pieces[i].box.contains(x, floor, z);
            if (!inside) continue;
            for (i32 y = floor - 1; y > region.min_y(); --y) {
                const u16 state = region.block(x, y, z);
                if (!world::is_air(state) && !in_state_set(ft::kSetLiquid, state)) break;
                region.set_block(x, y, z, ps::kCobblestone, 2);
            }
        }
}

// EndCityStructure.findGenerationPoint: seven blocks into the chunk, where one of its biomes can be
// in the column, turned some way, on the lowest ground at the corners of five blocks from there
// (Structure.getLowestYIn5by5Box) - no lower than 60 - and the city planned at once (end_city.cpp).
// (There is no isValidBiome of the place it found: the stub is made without one.)
bool start_end_city(StartContext& ctx, u32 structure, StartRandom& random) {
    const i32 x = ctx.cx * 16 + 7, z = ctx.cz * 16 + 7;
    if (!ctx.climate.could_exist_in_column(ctx.placements.biomes(structure), x, z, ctx.world.level_min_y() - 1,
                                           ctx.world.level_min_y() + ctx.world.level_height() - 1))
        return false;
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    const i32 dx = rotation == kClockwise90 || rotation == kClockwise180 ? -5 : 5;
    const i32 dz = rotation == kClockwise180 || rotation == kCounterclockwise90 ? -5 : 5;
    const i32 y = std::min(
        std::min(first_occupied(ctx, x, z, wg::kWorldSurfaceWg), first_occupied(ctx, x, z + dz, wg::kWorldSurfaceWg)),
        std::min(first_occupied(ctx, x + dx, z, wg::kWorldSurfaceWg), first_occupied(ctx, x + dx, z + dz, wg::kWorldSurfaceWg)));
    if (y < 60) return false;
    std::vector<EndCityPart> parts;
    generate_end_city(random, {x, y, z}, rotation, parts);
    PieceList list;
    for (const EndCityPart& part : parts) {
        Piece piece =
            template_piece(PieceType::kEndCityPiece, part.tmpl, part.at, end_city_settings(part.rotation, part.overwrite));
        piece.gen_depth = part.gen_depth;
        piece.own[kOverwrite] = part.overwrite;
        list.pieces.push_back(piece);
    }
    add_start(ctx, structure, list);
    return true;
}

// The template of a mansion's piece, by the name WoodlandMansionPieces gives it.
u16 mansion_template(std::string_view name) {
    for (const st::MansionTemplate& t : st::kMansionTemplates)
        if (t.name == name) return t.id;
    DCHECK(false);  // (the names are the game's, and its templates are all in the tables)
    return st::kMansionTemplates[0].id;
}

// ---------------------------------------------------------------------------- placing, and what a start saves

void place_template_piece(Placing& p, const Piece& piece, const References::Of& of, u32 index) {
    const st::Structure& structure = st::kStructures[of.start->structure];
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kIgloo: place_igloo(p, piece); break;
        case PieceType::kShipwreckPiece: place_shipwreck(p, piece, structure.param != 0, note_key(*of.start, index)); break;
        case PieceType::kOceanRuin: place_ocean_ruin(p, piece, st::kOceanRuins[structure.param].cold); break;
        case PieceType::kWoodlandMansionPiece: place_mansion(p, piece); break;
        case PieceType::kNetherFossil: place_nether_fossil(p, piece); break;
        case PieceType::kEndCityPiece: place_end_city(p, piece); break;
        default: place_portal(p, piece); break;
    }
}

void write_template_piece(nbt::Writer& w, const Start& start, const Piece& piece) {
    static constexpr std::string_view kRotations[4] = {"NONE", "CLOCKWISE_90", "CLOCKWISE_180",
                                                       "COUNTERCLOCKWISE_90"};  // (their names: LEGACY_CODEC)
    static constexpr std::string_view kMirrors[3] = {"NONE", "LEFT_RIGHT", "FRONT_BACK"};
    const st::Structure& structure = st::kStructures[start.structure];
    // TemplateStructurePiece.addAdditionalSaveData
    w.put_int("TPX", piece.own[kAtX]);
    w.put_int("TPY", piece.own[kAtY]);
    w.put_int("TPZ", piece.own[kAtZ]);
    std::string name = "minecraft:";
    name += template_name(static_cast<u32>(piece.own[kTemplate]));
    // (A mansion's piece keeps the name its plan gave it - "entrance" - not the template's.)
    if (static_cast<PieceType>(piece.type) == PieceType::kWoodlandMansionPiece) name = name.substr(name.rfind('/') + 1);
    // (Nor does an end city's: its templateName is "base_floor", the template end_city/base_floor.)
    if (static_cast<PieceType>(piece.type) == PieceType::kEndCityPiece) name = name.substr(name.rfind('/') + 1);
    w.put_string("Template", name);
    const std::string_view rotation = kRotations[piece.own[kRotation]];
    switch (static_cast<PieceType>(piece.type)) {
        case PieceType::kIgloo:
        case PieceType::kNetherFossil: w.put_string("Rot", rotation); break;
        case PieceType::kShipwreckPiece:
            w.put_byte("isBeached", structure.param != 0 ? 1 : 0);
            w.put_string("Rot", rotation);
            w.put_byte("height_adjusted", piece.own[kHeightAdjusted] ? 1 : 0);
            break;
        case PieceType::kOceanRuin:
            w.put_string("Rot", rotation);
            w.put_float("Integrity", std::bit_cast<float>(piece.own[kIntegrity]));
            w.put_string("BiomeType", st::kOceanRuins[structure.param].cold ? "COLD" : "WARM");
            w.put_byte("IsLarge", piece.own[kLarge] ? 1 : 0);
            break;
        case PieceType::kWoodlandMansionPiece:
            w.put_string("Rot", rotation);
            w.put_string("Mi", kMirrors[piece.own[kMirror]]);
            break;
        case PieceType::kEndCityPiece:
            w.put_string("Rot", rotation);
            w.put_byte("OW", piece.own[kOverwrite] ? 1 : 0);
            break;
        default: {
            const st::PortalSetup& setup = st::kPortalSetups[piece.own[kSetup]];
            w.put_string("Rotation", rotation);
            w.put_string("Mirror", kMirrors[piece.own[kMirror]]);
            w.put_string("VerticalPlacement", st::kPortalPlacementNames[static_cast<u32>(setup.placement)]);
            w.begin_compound("Properties");
            w.put_byte("cold", piece.own[kPortalFlags] & kPortalCold ? 1 : 0);
            w.put_float("mossiness", setup.mossiness);
            w.put_byte("air_pocket", piece.own[kPortalFlags] & kPortalAirPocket ? 1 : 0);
            w.put_byte("overgrown", setup.overgrown ? 1 : 0);
            w.put_byte("vines", setup.vines ? 1 : 0);
            w.put_byte("replace_with_blackstone", setup.replace_with_blackstone ? 1 : 0);
            w.end_compound();
            break;
        }
    }
}

}  // namespace worldgen
