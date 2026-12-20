// SPDX-License-Identifier: GPL-3.0-or-later
// StructureTemplate.placeInWorld, and the two features that are a template: TemplateFeature (the
// desert's well, a sulfur spring) and FossilFeature.
//
// A template is placed in vanilla's order: a palette is drawn; every block of it goes through the
// processors before one is set (processBlockInfos) - only the blocks in the settings' box, unless a
// processor is one that looks at the whole piece; then each is set, with a block entity's tag where
// it carries one and water left in what can hold it; then the entities; then the block updates, at
// the template's edge and of every block it set.
#include "worldgen/template.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "nbt/nbt.hpp"
#include "worldgen/props.hpp"
#include "worldgen/shape.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP
#include PROTO_GEN_WORLDGEN_TEMPLATES_HPP
#include PROTO_GEN_WORLDGEN_TURNS_HPP

namespace worldgen {

namespace tpl = proto::gen::worldgen::tpl;
namespace turns = proto::gen::worldgen::structure;
namespace st = proto::gen::worldgen::structure;

namespace {

namespace blk = proto::gen::block;

const tpl::Block* blocks_of(const tpl::Palette& palette) {
    return reinterpret_cast<const tpl::Block*>(tpl::kBlockBytes) + palette.first;
}

// StructurePlaceSettings.getRandomPalette: one of the template's palettes, by the settings' source -
// or one made of the template's place.
const tpl::Palette& draw_palette(const tpl::Template& t, Pos position, const TemplateSettings& s) {
    const i32 count = t.palettes;
    const i32 pick =
        s.random ? s.random->next_int(count) : LegacyRandom(position_seed(position.x, position.y, position.z)).next_int(count);
    return tpl::kPalettes[t.palette + static_cast<u32>(pick)];
}

// StructureTemplate.transform, of a place that is no block's (an entity's).
void transform(double& x, double& z, u32 mirror, u32 rotation, Pos pivot) {
    switch (mirror) {
        case kMirrorLeftRight: z = 1.0 - z; break;
        case kMirrorFrontBack: x = 1.0 - x; break;
        default: break;
    }
    const double from_x = x, from_z = z;
    switch (rotation) {
        case kCounterclockwise90:
            x = static_cast<double>(pivot.x - pivot.z) + from_z;
            z = static_cast<double>(pivot.x + pivot.z + 1) - from_x;
            break;
        case kClockwise90:
            x = static_cast<double>(pivot.x + pivot.z + 1) - from_z;
            z = static_cast<double>(pivot.z - pivot.x) + from_x;
            break;
        case kClockwise180:
            x = static_cast<double>(pivot.x + pivot.x + 1) - from_x;
            z = static_cast<double>(pivot.z + pivot.z + 1) - from_z;
            break;
        default: break;
    }
}

// Mth.wrapDegrees
float wrap_degrees(float degrees) {
    float f = std::fmod(degrees, 360.0f);
    if (f >= 180.0f) f -= 360.0f;
    if (f < -180.0f) f += 360.0f;
    return f;
}

// RuleTest.test, of a structure processor's rule: with the source of the block it is asked about.
bool rule_holds(const ft::Rule& rule, u32 state, i32 y, LegacyRandom& random) {
    if (rule.op == ft::RuleOp::kRandomStateIn)
        return in_state_set(static_cast<u32>(rule.a), state) && random.next_float() < std::bit_cast<float>(rule.b);
    return test(rule, state, y);
}

// BlockBehaviour.withPropertiesOf, to the block of mossy stone bricks that is stairs, a slab or a wall as the state is.
u16 mossy_of(u16 state) {
    const auto* const end = ft::age::kMossy + ft::age::kMossyCount;
    const auto* const row = std::lower_bound(ft::age::kMossy, end, state, [](const u16(&r)[2], u16 s) { return r[0] < s; });
    return row != end && (*row)[0] == state ? (*row)[1] : state;
}

// BlockAgeProcessor.processBlock: stone that cracks and gathers moss.
template <class Random>
void age(FeatureWork::TemplateBlock& b, float mossiness, Random& random) {
    namespace age = ft::age;
    const u16 state = b.state;
    // getRandomFacingStairs: one of four ways, the top half or the bottom.
    const auto stairs = [&](const u16(&of)[4][2]) {
        const i32 facing = random.next_int(4);
        const i32 half = random.next_int(2);
        return of[facing][half];
    };
    // getRandomBlock: a mossy one with the chance of the mossiness, and of the two either.
    const auto pick = [&](const u16(&plain)[2], const u16(&mossy)[2]) {
        if (random.next_float() < mossiness) return mossy[random.next_int(2)];
        return plain[random.next_int(2)];
    };
    if (in_state_set(age::kSetStone, state)) {
        if (!(random.next_float() < 0.5f)) return;
        const u16 plain_stairs = stairs(age::kStoneBrickStairs);
        const u16 mossy_stairs = stairs(age::kMossyStoneBrickStairs);
        const u16 plain[2] = {age::kCrackedStoneBricks, plain_stairs}, mossy[2] = {age::kMossyStoneBricks, mossy_stairs};
        b.state = pick(plain, mossy);
    } else if (in_state_set(age::kSetStairs, state)) {
        if (!(random.next_float() < 0.5f)) return;
        const u16 plain[2] = {age::kStoneSlab, age::kStoneBrickSlab}, mossy[2] = {mossy_of(state), age::kMossyStoneBrickSlab};
        b.state = pick(plain, mossy);
    } else if (in_state_set(age::kSetSlabs, state) || in_state_set(age::kSetWalls, state)) {
        if (random.next_float() < mossiness) b.state = mossy_of(state);
    } else if (in_state_set(age::kSetObsidian, state)) {
        if (random.next_float() < 0.15f) b.state = age::kCryingObsidian;
    }
}

struct Placer {
    Region& region;
    FeatureWork& work;

    // RuleProcessor.processBlock: the first rule that holds - for the block as it is, and for what is
    // in the world there - says what the block becomes. Its source is one made of the block's place.
    bool apply_rules(FeatureWork::TemplateBlock& b, const ft::Processor& p, Pos reference) {
        LegacyRandom own(position_seed(b.pos.x, b.pos.y, b.pos.z));
        for (u32 r = p.rules; r < p.rules + u32{p.rule_count}; ++r) {
            const ft::ProcessorRule& rule = ft::kProcessorRules[r];
            if (!rule_holds(ft::kRules[rule.input], b.state, b.pos.y, own)) continue;
            if (!rule_holds(ft::kRules[rule.location], region.block(b.pos.x, b.pos.y, b.pos.z), b.pos.y, own)) continue;
            if (rule.position != 0) {
                // AxisAlignedLinearPosTest: its draw whatever the distance, against a chance that grows with it
                // (Mth.inverseLerp, Mth.clampedLerp: in floats).
                const ft::PositionTest& test = ft::kPositionTests[rule.position - 1];
                const i32 along = test.axis == 0   ? b.pos.x - reference.x
                                  : test.axis == 1 ? b.pos.y - reference.y
                                                   : b.pos.z - reference.z;
                const float distance = static_cast<float>(std::abs(along));
                const float drawn = own.next_float();
                const float factor = (distance - static_cast<float>(test.min_dist)) /
                                     (static_cast<float>(test.max_dist) - static_cast<float>(test.min_dist));
                const float chance = factor < 0.0f   ? test.min_chance
                                     : factor > 1.0f ? test.max_chance
                                                     : test.min_chance + factor * (test.max_chance - test.min_chance);
                if (drawn > chance) continue;
            }
            b.state = rule.output_state;
            if (rule.loot_table != 0) {  // AppendLoot: a table, and a seed off the same source
                b.loot = rule.loot_table;
                b.loot_seed = own.next_long();
                b.tagged = true;
            }
            return true;
        }
        return false;
    }

    // StructureProcessor.processBlock, one after the other: what becomes of a block, or nothing.
    // `local_y`: how high the block is in its template.
    bool process(FeatureWork::TemplateBlock& b, const TemplateSettings& s, i32 local_y) {
        // (StructurePlaceSettings.getRandom(pos): the settings' source, or one of the block's place.)
        const auto drawn = [&](auto&& with) {
            if (s.random) return with(*s.random);
            LegacyRandom own(position_seed(b.pos.x, b.pos.y, b.pos.z));
            return with(own);
        };
        for (u32 i = 0; i < s.processor_count; ++i) {
            const ft::Processor& p = s.processors[i];
            switch (p.op) {
                case ft::ProcessorOp::kBlockIgnore:
                    if (in_state_set(p.set, b.state)) return false;
                    break;
                case ft::ProcessorOp::kBlockRot:
                    if (p.set != 0 && !in_state_set(p.set - 1u, b.state)) break;
                    if (drawn([&](auto& random) { return random.next_float() > p.value; })) return false;
                    break;
                case ft::ProcessorOp::kProtectedBlocks:
                    if (in_state_set(p.set, region.block(b.pos.x, b.pos.y, b.pos.z))) return false;
                    break;
                case ft::ProcessorOp::kRule: apply_rules(b, p, s.reference); break;
                case ft::ProcessorOp::kBlockAge:
                    drawn([&](auto& random) {
                        age(b, p.value, random);
                        return 0;
                    });
                    break;
                case ft::ProcessorOp::kLavaSubmerged:
                    // LavaSubmergedBlockProcessor: where lava was, what does not fill its block is lava still.
                    if (world::block_of(region.block(b.pos.x, b.pos.y, b.pos.z)) == world::block_of(blk::kLava) &&
                        !in_state_set(ft::kSetShapeFull, b.state))
                        b.state = static_cast<u16>(blk::kLava);
                    break;
                case ft::ProcessorOp::kBlackstoneReplace: {
                    // BlackstoneReplaceProcessor: stone, its bricks and its cobble are blackstone in the nether.
                    const ft::Replaced* end = ft::kBlackstone + ft::kBlackstoneCount;
                    const ft::Replaced* found = std::lower_bound(
                        ft::kBlackstone, end, b.state, [](const ft::Replaced& row, u16 state) { return row.from < state; });
                    if (found != end && found->from == b.state) b.state = found->to;
                    break;
                }
                case ft::ProcessorOp::kCapped: break;  // (all of its work is done once every block is through: cap)
                case ft::ProcessorOp::kJigsawReplacement: {
                    // JigsawReplacementProcessor: a jigsaw block is the state its tag names - nothing, where
                    // that is a structure void or no state at all - and carries no tag any more.
                    if (b.tag == 0 || tpl::kTags[b.tag - 1].kind != tpl::TagKind::kJigsaw) break;
                    const u16 becomes = tpl::kJigsaws[tpl::kTags[b.tag - 1].jigsaw].state;
                    if (becomes == 0xFFFF || world::block_of(becomes) == world::block_of(blk::kStructureVoid)) return false;
                    b.state = becomes;
                    b.tag = 0;
                    b.tagged = false;
                    break;
                }
                case ft::ProcessorOp::kGravity:
                    // GravityProcessor (WORLD_SURFACE_WG, -1): on the ground of its column, as the terrain was made.
                    b.pos.y = region.height(world::heightmap::kWorldSurfaceWg, b.pos.x, b.pos.z) - 1 + local_y;
                    break;
            }
        }
        return true;
    }

    // CappedProcessor.finalizeProcessing: its rules, block after block in an order drawn from the
    // world's seed and the template's place, until so many blocks were changed.
    void cap(const ft::Processor& p, Pos position, Pos reference) {
        std::vector<FeatureWork::TemplateBlock>& blocks = work.template_blocks;
        if (p.set == 0 || blocks.empty()) return;
        LegacyRandom random = LegacyRandom(region.world().seed()).fork_positional().at(position.x, position.y, position.z);
        const i32 count = static_cast<i32>(blocks.size());
        const i32 most = std::min(static_cast<i32>(p.set), count);
        std::vector<i32>& order = work.template_order;
        order.resize(blocks.size());
        for (i32 i = 0; i < count; ++i) order[static_cast<usize>(i)] = i;
        for (i32 i = count; i > 1; --i)
            std::swap(order[static_cast<usize>(i - 1)], order[static_cast<usize>(random.next_int(i))]);  // Util.toShuffledList
        i32 replaced = 0;
        for (i32 i = 0; i < count && replaced < most; ++i)
            replaced += apply_rules(blocks[static_cast<usize>(order[static_cast<usize>(i)])], p, reference);
    }

    // SimpleWaterloggedBlock.placeLiquid: water handed to a block that can hold it.
    void place_liquid(Pos p, u16 state, u16 fluid_of) {
        if (!in_state_set(ft::kSetTakesWater, state) || !in_state_set(ft::kSetWaterSource, fluid_of)) return;
        if (in_state_set(ft::kSetCampfires, state)) {
            // CampfireBlock.placeLiquid: it goes out. (One that burned reaches for its block entity as it
            // does - which a chunk in the making then saves in full: that is not followed, and counted.)
            if (prop::flag(state, ft::Prop::kLit)) {
                trace_unported("a campfire put out by the state", state);
                region.note_unported_shapes(1);
            }
            state = prop::with_flag(state, ft::Prop::kLit, false);
        } else if (in_state_set(ft::kSetCandles, state)) {
            state = prop::with_flag(state, ft::Prop::kLit, false);  // CandleBlock.placeLiquid: it goes out too
        }
        region.set_block(p.x, p.y, p.z, prop::with_flag(state, ft::Prop::kWaterlogged, true), 3);
        region.schedule_tick(p.x, p.y, p.z, world::fluid::kWater, true);
    }

    // What the block entity of a template's block saves once it has read the block's tag
    // (BlockEntity.loadWithComponents, then saveWithFullMetadata). A container draws a seed for its
    // loot, and keeps it where its tag names a loot table.
    void write_block_entity(const FeatureWork::TemplateBlock& b, FeatureRandom& random) {
        if (!region.block_entity(b.pos.x, b.pos.y, b.pos.z)) return;  // (the state has none)
        base::ByteBuf& tag = work.tag;
        tag.len = 0;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        if (b.loot != 0) {
            // BrushableBlockEntity, with what a rule gave it: a loot table, and its seed unless that is nothing.
            w.put_string("LootTable", ft::kLootTables[b.loot]);
            if (b.loot_seed != 0) w.put_long("LootTableSeed", b.loot_seed);
            end_block_entity(w, "minecraft:brushable_block", b.pos);
        } else {
            if (b.tag == 0) return;
            const tpl::Tag& made = tpl::kTags[b.tag - 1];
            if (made.kind != tpl::TagKind::kBlockEntity) return;  // (a tag no block entity reads: it stays as it was made)
            const i64 seed = made.draws ? random.next_long() : 0;
            w.put_raw({tpl::kBytes + made.bytes, made.len});
            if (made.keeps && seed != 0) w.put_long("LootTableSeed", seed);
            w.put_string("id", tpl::kNames[made.name]);
            w.put_int("x", b.pos.x);
            w.put_int("y", b.pos.y);
            w.put_int("z", b.pos.z);
            w.end_compound();
        }
        region.set_block_entity_tag(b.pos.x, b.pos.y, b.pos.z, {tag.data, tag.len});
    }

    // Mob.finalizeSpawn of a template's entity that is a mob (StructurePlaceSettings.finalizeEntities):
    // what its kind draws from the region's source - which whatever asks that source next goes on
    // from. A kind that is no mob draws nothing; one that is not written here is counted.
    void finalize(std::string_view id, u32 word, bool has_bonus) {
        WorldRandom& source = region.random();
        // Mob.finalizeSpawn: how far it follows (RandomSource.triangle: two doubles) - unless the template
        // saved it with that already - and whether it is left-handed.
        const auto mob = [&]() {
            if (!has_bonus) {
                source.next_double();
                source.next_double();
            }
            source.next_float();
        };
        if (id == "minecraft:cushion" || id == "minecraft:armor_stand") return;  // (decoration: no mobs)
        // Their classes add nothing to Mob's that draws. (AgeableMob draws for a baby from the second of
        // a group on: each mob of a template is the first of a group of its own. Which villager a
        // biome makes of one is not drawn.)
        if (id == "minecraft:iron_golem" || id == "minecraft:allay" || id == "minecraft:villager" || id == "minecraft:camel")
            return mob();
        if (id == "minecraft:cat") {
            // Cat.finalizeSpawn: the mob's own first, then which cat it is and how it sounds.
            mob();
            source.next_int(st::kVillageCatVariants);
            source.next_int(st::kCatSoundVariants);
            return;
        }
        if (id == "minecraft:cow" || id == "minecraft:pig") {
            // Cow.finalizeSpawn, Pig.finalizeSpawn: the one variant of the biome, drawn among one; a sound.
            source.next_int(1);
            source.next_int(id == "minecraft:cow" ? st::kCowSoundVariants : st::kPigSoundVariants);
            return mob();
        }
        if (id == "minecraft:sheep") {
            // SheepColorSpawnRules: a colour by weight - 5, 5, 5, 3 and, with 82 of the hundred, the
            // common one, which is pink once in five hundred. (Which colours they are is the biome's.)
            if (source.next_int(100) >= 18) source.next_int(500);
            return mob();
        }
        if (id == "minecraft:horse") {
            // Horse.finalizeSpawn: one of seven coats and of five markings; AbstractHorse.randomizeAttributes:
            // its health (15 + two dice), its speed and its jump (three doubles each).
            source.next_int(7);
            source.next_int(5);
            source.next_int(8);
            source.next_int(9);
            for (int i = 0; i < 6; ++i) source.next_double();
            return mob();
        }
        if (id == "minecraft:zombie_villager") {
            // Zombie.finalizeSpawn, as in a world that is young and not hard (add_drowned says why): the
            // mob's own; whether it picks things up; whether it is a baby - which may come riding a
            // chicken; whether it breaks doors; no armour (Mob.populateDefaultEquipmentSlots), a
            // weapon once in a hundred, and then the chance that the weapon is enchanted.
            mob();
            source.next_float();
            if (source.next_float() < 0.05f) {
                if (!(static_cast<double>(source.next_float()) < 0.05) && static_cast<double>(source.next_float()) < 0.05) {
                    trace_unported("a chicken jockey (a word of the template tables)", word);
                    region.note_unported_shapes(1);  // (the chicken is not made: one zombie villager in four hundred)
                }
            }
            source.next_float();
            source.next_float();
            if (source.next_float() < 0.01f) {
                source.next_int(6);
                source.next_float();
            }
            return;
        }
        if (id == "minecraft:piglin") {
            // Piglin.finalizeSpawn of one that a structure makes - grown, with a weapon in its hand and no
            // armour, as every piglin of a template is saved (gen_templates.py looks): how long until it
            // hunts (PiglinAi.initMemories: thirty seconds to two minutes), a piece of golden armour one
            // time in ten for each of the four, the chance that what it holds and what it then wears is
            // enchanted - none, in a world that is young - and the mob's own.
            source.next_int(1801);
            i32 worn = 0;
            for (int i = 0; i < 4; ++i) worn += source.next_float() < 0.1f;
            for (i32 i = 0; i < 1 + worn; ++i) source.next_float();
            return mob();
        }
        if (id == "minecraft:piglin_brute") return mob();  // (its axe and its home are not drawn)
        if (id == "minecraft:hoglin") {
            source.next_float();  // Hoglin.finalizeSpawn: a young one, one time in five
            return mob();
        }
        trace_unported("finalizeSpawn of the entity (a word of the template tables)", word);
        region.note_unported_shapes(1);
    }

    // StructureTemplate.placeEntities: each entity of the template whose block lies in the box, as
    // the tag it is to be made of - its own, where it comes to stand, and how it is turned by then
    // (Entity.rotate, Entity.mirror).
    void place_entities(const tpl::Template& t, Pos position, const TemplateSettings& s) {
        for (u32 i = t.entity; i < t.entity + u32{t.entities}; ++i) {
            const tpl::Entity& e = tpl::kEntities[i];
            const Pos local = transform(Pos{e.block_x, e.block_y, e.block_z}, s.mirror, s.rotation, s.pivot);
            const Pos block{local.x + position.x, local.y + position.y, local.z + position.z};
            if (s.boxed && !s.box.contains(block.x, block.y, block.z)) continue;
            double x = e.x, z = e.z;
            transform(x, z, s.mirror, s.rotation, s.pivot);
            x += static_cast<double>(position.x);
            const double y = e.y + static_cast<double>(position.y);
            z += static_cast<double>(position.z);
            const float angle = wrap_degrees(e.yaw);
            float turned = angle;
            switch (s.rotation) {
                case kClockwise180: turned = angle + 180.0f; break;
                case kCounterclockwise90: turned = angle + 270.0f; break;
                case kClockwise90: turned = angle + 90.0f; break;
                default: break;
            }
            float mirrored = angle;
            switch (s.mirror) {
                case kMirrorFrontBack: mirrored = -angle; break;
                case kMirrorLeftRight: mirrored = 180.0f - angle; break;
                default: break;
            }
            const float yaw = turned + (mirrored - e.yaw);
            const float pitch = std::clamp(std::fmod(e.pitch, 360.0f), -90.0f, 90.0f);
            base::ByteBuf& tag = work.tag;
            tag.len = 0;
            nbt::Writer w(tag);
            w.root(nbt::kCompound);
            w.put_raw({tpl::kBytes + e.bytes, e.len});
            w.begin_list("Pos", nbt::kDouble, 3);
            w.put_double(x);
            w.put_double(y);
            w.put_double(z);
            w.begin_list("Rotation", nbt::kFloat, 2);
            w.put_float(yaw);
            w.put_float(pitch);
            if (e.block_pos) {
                const i32 at[3] = {block.x, block.y, block.z};
                w.put_int_array("block_pos", at);
            }
            w.end_compound();
            region.add_entity(static_cast<i32>(std::floor(x)), static_cast<i32>(std::floor(z)), {tag.data, tag.len});
            if (s.finalize_entities) finalize(tpl::kNames[e.id], e.id, e.spawn_bonus);  // (Mob.finalizeSpawn, after it is added)
        }
    }

    // StructureTemplate.placeInWorld
    bool place(const tpl::Template& t, Pos position, const TemplateSettings& s, FeatureRandom& random, u32 flags) {
        if (t.palettes == 0) return false;
        const tpl::Palette& palette = draw_palette(t, position, s);
        if ((palette.count == 0 && (s.ignore_entities || t.entities == 0)) || t.size_x < 1 || t.size_y < 1 || t.size_z < 1)
            return false;
        // processBlockInfos: every block of the palette through the processors, before one is set -
        // of the blocks in the box only, unless a processor looks at the whole piece.
        bool whole = false;
        for (u32 i = 0; i < s.processor_count; ++i) whole |= s.processors[i].op == ft::ProcessorOp::kCapped;
        std::vector<FeatureWork::TemplateBlock>& blocks = work.template_blocks;
        blocks.clear();
        const tpl::Block* const of = blocks_of(palette);
        u64 unported = 0;
        for (u32 i = 0; i < palette.count; ++i) {
            const tpl::Block& made = of[i];
            const Pos local = transform(Pos{made.x, made.y, made.z}, s.mirror, s.rotation, s.pivot);
            FeatureWork::TemplateBlock b{{position.x + local.x, position.y + local.y, position.z + local.z},
                                         made.state,
                                         static_cast<u16>(made.tag ? t.tag + made.tag : 0),
                                         made.tag != 0,
                                         0,
                                         0};
            if (!whole && s.boxed && !s.box.contains(b.pos.x, b.pos.y, b.pos.z)) continue;
            if (!process(b, s, made.y)) continue;
            // (A block entity's tag goes with the block it was made for: a processor that made another
            // block of it and left the tag is one this has no word for - but for a chest that lava took,
            // LavaSubmergedBlockProcessor: the tag is still there, and nothing reads it, as lava has no
            // block entity.)
            if (b.tag != 0 && b.loot == 0 && tpl::kTags[b.tag - 1].kind == tpl::TagKind::kBlockEntity &&
                world::block_of(b.state) != world::block_of(made.state) &&
                world::block_of(b.state) != world::block_of(blk::kLava)) {
                trace_unported("a block entity's tag left with the state", b.state);
                ++unported;
            }
            blocks.push_back(b);
        }
        for (u32 i = 0; i < s.processor_count; ++i)
            if (s.processors[i].op == ft::ProcessorOp::kCapped) cap(s.processors[i], position, s.reference);

        std::vector<Pos>& placed = work.template_placed;
        std::vector<Pos>& to_fill = work.template_fill;
        JavaHashSet& locked = work.template_locked;
        placed.clear();
        to_fill.clear();
        locked.clear();
        ShapeBox box{0, 0, 0, 0, 0, 0};
        for (const FeatureWork::TemplateBlock& b : blocks) {
            const Pos p = b.pos;
            if (s.boxed && !s.box.contains(p.x, p.y, p.z)) continue;
            const u16 before = s.waterlog ? region.block(p.x, p.y, p.z) : world::kAir;  // (its fluid: what the place held)
            const u16 state = turned_state(b.state, s.mirror, s.rotation);
            // A block with a tag takes the place of a barrier: whatever block entity was there is gone.
            if (b.tagged) region.set_block(p.x, p.y, p.z, static_cast<u16>(blk::kBarrier), 820);
            if (!region.set_block(p.x, p.y, p.z, state, flags)) continue;
            if (placed.empty()) {
                box = {p.x, p.y, p.z, p.x, p.y, p.z};
            } else {
                box.x0 = std::min(box.x0, p.x), box.x1 = std::max(box.x1, p.x);
                box.y0 = std::min(box.y0, p.y), box.y1 = std::max(box.y1, p.y);
                box.z0 = std::min(box.z0, p.z), box.z1 = std::max(box.z1, p.z);
            }
            placed.push_back(p);
            if (b.tagged) write_block_entity(b, random);
            if (!s.waterlog) continue;
            // Water stays in what is put into it: a block that holds a source of its own keeps it (and
            // gives none away below), one that can take water takes what was there.
            if (in_state_set(ft::kSetFluidSource, state)) {
                locked.add(p.x, p.y, p.z);
            } else if (in_state_set(ft::kSetLiquidContainer, state)) {
                place_liquid(p, state, before);
                if (!in_state_set(ft::kSetFluidSource, before)) to_fill.push_back(p);
            }
        }
        // What took no water takes it from a source above or beside it that the template did not bring.
        constexpr u32 kFrom[5] = {world::kUp, world::kNorth, world::kEast, world::kSouth, world::kWest};
        for (bool filled = true; filled && !to_fill.empty();) {
            filled = false;
            for (usize i = 0; i < to_fill.size();) {
                const Pos p = to_fill[i];
                u16 fluid_of = region.block(p.x, p.y, p.z);
                for (u32 d = 0; d < 5 && !in_state_set(ft::kSetFluidSource, fluid_of); ++d) {
                    const Pos n{p.x + world::kStepX[kFrom[d]], p.y + world::kStepY[kFrom[d]], p.z + world::kStepZ[kFrom[d]]};
                    const u16 beside = region.block(n.x, n.y, n.z);
                    if (in_state_set(ft::kSetFluidSource, beside) && !locked.contains(n.x, n.y, n.z)) fluid_of = beside;
                }
                if (in_state_set(ft::kSetFluidSource, fluid_of)) {
                    const u16 state = region.block(p.x, p.y, p.z);
                    if (in_state_set(ft::kSetLiquidContainer, state)) {
                        place_liquid(p, state, fluid_of);
                        filled = true;
                        to_fill.erase(to_fill.begin() + static_cast<std::ptrdiff_t>(i));
                        continue;
                    }
                }
                ++i;
            }
        }
        if (!placed.empty() && !s.known_shape) {
            // The blocks at the template's edge and their neighbours are told of each other, then every
            // block that was set of all six of its own.
            work.shape.assign((box.cells() + 63) / 64, 0);
            ShapeBits shape{work.shape, box};
            for (const Pos p : placed) shape.fill(p.x, p.y, p.z);
            update_shape_at_edge(region, shape, flags & ~1u);
            for (const Pos p : placed) {
                const u16 state = region.block(p.x, p.y, p.z);
                const u16 made = update_from_neighbour_shapes(region, state, p.x, p.y, p.z, unported);
                if (made != state) region.set_block(p.x, p.y, p.z, made, (flags & ~1u) | 16);
            }
        }
        if (unported) region.note_unported_shapes(unported);
        if (!s.ignore_entities) place_entities(t, position, s);
        return true;
    }
};

}  // namespace

Pos template_size(u32 id) {
    const tpl::Template& t = tpl::kTemplates[id];
    return {t.size_x, t.size_y, t.size_z};
}

std::string_view template_name(u32 id) { return tpl::kTemplates[id].name; }

void template_jigsaws(u32 id, Pos position, u32 rotation, std::vector<TemplateJigsaw>& out) {
    const tpl::Template& t = tpl::kTemplates[id];
    if (t.palettes == 0) return;
    // (A piece of a jigsaw has one palette: gen_jigsaw.py holds every template of a pool to that.)
    const tpl::Palette& palette = tpl::kPalettes[t.palette];
    const tpl::Block* const of = blocks_of(palette);
    for (u32 i = 0; i < palette.count; ++i) {
        if (of[i].tag == 0) continue;
        const tpl::Tag& tag = tpl::kTags[t.tag + of[i].tag - 1];
        if (tag.kind != tpl::TagKind::kJigsaw) continue;
        const tpl::Jigsaw& j = tpl::kJigsaws[tag.jigsaw];
        const Pos local = transform(Pos{of[i].x, of[i].y, of[i].z}, kMirrorNone, rotation, Pos{0, 0, 0});
        out.push_back({{position.x + local.x, position.y + local.y, position.z + local.z},
                       turned_state(of[i].state, kMirrorNone, rotation),
                       j.name,
                       j.target,
                       j.pool,
                       j.rollable,
                       j.placement_priority,
                       j.selection_priority});
    }
}

Pos transform(Pos p, u32 mirror, u32 rotation, Pos pivot) {
    i32 x = p.x, z = p.z;
    switch (mirror) {
        case kMirrorLeftRight: z = -z; break;
        case kMirrorFrontBack: x = -x; break;
        default: break;
    }
    switch (rotation) {
        case kCounterclockwise90: return {pivot.x - pivot.z + z, p.y, pivot.x + pivot.z - x};
        case kClockwise90: return {pivot.x + pivot.z - z, p.y, pivot.z - pivot.x + x};
        case kClockwise180: return {pivot.x + pivot.x - x, p.y, pivot.z + pivot.z - z};
        default: return {x, p.y, z};
    }
}

Box template_box(u32 id, Pos position, u32 rotation, Pos pivot, u32 mirror) {
    const tpl::Template& t = tpl::kTemplates[id];
    const Pos a = transform(Pos{0, 0, 0}, mirror, rotation, pivot);
    const Pos b = transform(Pos{t.size_x - 1, t.size_y - 1, t.size_z - 1}, mirror, rotation, pivot);
    return {std::min(a.x, b.x) + position.x, std::min(a.y, b.y) + position.y, std::min(a.z, b.z) + position.z,
            std::max(a.x, b.x) + position.x, std::max(a.y, b.y) + position.y, std::max(a.z, b.z) + position.z};
}

u16 turned_state(u16 state, u32 mirror, u32 rotation) {
    const auto turn = [](u16 from, turns::Turn by) {
        return load_le<u16>(turns::kTurnBytes + (usize{from} * turns::kTurns + by) * 2);
    };
    if (mirror == kMirrorLeftRight) state = turn(state, turns::kMirrorLeftRight);
    if (mirror == kMirrorFrontBack) state = turn(state, turns::kMirrorFrontBack);
    switch (rotation) {
        case kClockwise90: return turn(state, turns::kClockwise90);
        case kClockwise180: return turn(state, turns::kClockwise180);
        case kCounterclockwise90: return turn(state, turns::kCounterclockwise90);
        default: return state;
    }
}

bool TemplatePlacer::place(u32 id, Pos position, const TemplateSettings& settings, FeatureRandom& random, u32 flags) {
    Placer placer{region_, work_};
    return placer.place(tpl::kTemplates[id], position, settings, random, flags);
}

u32 TemplatePlacer::marker_count(u32 id, Pos position, const TemplateSettings& s) {
    const tpl::Template& t = tpl::kTemplates[id];
    work_.template_marks.clear();
    work_.template_words.clear();
    if (t.palettes == 0) return 0;
    const tpl::Palette& palette = draw_palette(t, position, s);
    const tpl::Block* const of = blocks_of(palette);
    for (u32 i = 0; i < palette.count; ++i) {
        if (of[i].tag == 0) continue;
        const tpl::Tag& tag = tpl::kTags[t.tag + of[i].tag - 1];
        if (tag.kind != tpl::TagKind::kMarker) continue;
        const Pos local = transform(Pos{of[i].x, of[i].y, of[i].z}, s.mirror, s.rotation, s.pivot);
        const Pos at{position.x + local.x, position.y + local.y, position.z + local.z};
        if (s.boxed && !s.box.contains(at.x, at.y, at.z)) continue;
        work_.template_marks.push_back(at);
        work_.template_words.push_back(tpl::kNames[tag.name]);
    }
    return static_cast<u32>(work_.template_marks.size());
}

void TemplatePlacer::replace_jigsaws(u32 id, Pos position, const TemplateSettings& s) {
    const tpl::Template& t = tpl::kTemplates[id];
    if (t.palettes == 0) return;
    const tpl::Palette& palette = draw_palette(t, position, s);
    const tpl::Block* const of = blocks_of(palette);
    for (u32 i = 0; i < palette.count; ++i) {
        if (of[i].tag == 0) continue;
        const tpl::Tag& tag = tpl::kTags[t.tag + of[i].tag - 1];
        if (tag.kind != tpl::TagKind::kJigsaw) continue;
        const Pos local = transform(Pos{of[i].x, of[i].y, of[i].z}, s.mirror, s.rotation, s.pivot);
        const Pos at{position.x + local.x, position.y + local.y, position.z + local.z};
        if (s.boxed && !s.box.contains(at.x, at.y, at.z)) continue;
        // (A tag that names no state: air - TemplateStructurePiece.postProcess goes on with what it had.)
        const u16 becomes = tpl::kJigsaws[tag.jigsaw].state;
        region_.set_block(at.x, at.y, at.z, becomes == 0xFFFF ? world::kAir : becomes, 3);
    }
}

// TemplateFeature: one of its templates, turned one of four ways, with the middle of its floor at
// the origin.
bool Decorator::place_template(const ft::TemplateFeature& feature, FeatureRandom& random, Pos origin) {
    const u32 id = pick_weighted(ft::kTemplateEntries, feature.entries, feature.entry_count, feature.total_weight, random);
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Util.getRandom(entry.rotations()): all four, by ordinal
    const Pos size = template_size(id);
    // getRotatedOffset: half the template's size to the west and half to the north, as the template is turned.
    const Pos offset = transform(Pos{-(size.x / 2), 0, -(size.z / 2)}, kMirrorNone, rotation, Pos{0, 0, 0});
    TemplateSettings settings;
    settings.rotation = rotation;
    settings.random = &random;
    settings.add(ft::ProcessorList{feature.processors, feature.processor_count});
    return TemplatePlacer(region_, work_).place(id, {origin.x + offset.x, origin.y, origin.z + offset.z}, settings, random, 3);
}

// FossilFeature: a skull or a spine of bone under the ground, with ore laid over it - where no more
// than so many corners of it would hang in the open.
bool Decorator::place_fossil(const ft::Fossil& fossil, FeatureRandom& random, Pos origin) {
    Region& region = region_;
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    const i32 index = random.next_int(static_cast<i32>(fossil.count));
    const ft::FossilTemplates& pair = ft::kFossilTemplates[fossil.structures + static_cast<u32>(index)];
    const Pos base = template_size(pair.fossil);
    const i32 chunk_x = origin.x >> 4, chunk_z = origin.z >> 4;
    TemplateSettings settings;
    settings.rotation = rotation;
    settings.random = &random;
    // (Nothing beyond the chunks around the one it is in, at any height of the world.)
    settings.boxed = true;
    settings.box = {chunk_x * 16 - 16,
                    region.min_y(),
                    chunk_z * 16 - 16,
                    chunk_x * 16 + 15 + 16,
                    region.min_y() + region.world_height() - 1,
                    chunk_z * 16 + 15 + 16};
    // StructureTemplate.getSize(rotation)
    const bool quarter = rotation == kClockwise90 || rotation == kCounterclockwise90;
    const i32 size_x = quarter ? base.z : base.x, size_z = quarter ? base.x : base.z;
    const Pos low{origin.x - size_x / 2, origin.y, origin.z - size_z / 2};
    i32 lowest = origin.y;
    for (i32 x = 0; x < size_x; ++x)
        for (i32 z = 0; z < size_z; ++z)
            lowest = std::min(lowest, region.height(world::heightmap::kOceanFloorWg, low.x + x, low.z + z));
    const i32 depth = random.next_int(10);
    const i32 target_y = std::max(lowest - 15 - depth, region.min_y() + 10);
    // getZeroPositionWithTransform: where the template's own corner comes to lie once it is turned.
    Pos target{low.x, target_y, low.z};
    switch (rotation) {
        case kClockwise90: target.x += base.z - 1; break;
        case kClockwise180: target.x += base.x - 1, target.z += base.z - 1; break;
        case kCounterclockwise90: target.z += base.x - 1; break;
        default: break;
    }
    // countEmptyCorners, of the template's box (getBoundingBox): air, water or lava at a corner.
    const Pos far = transform(Pos{base.x - 1, base.y - 1, base.z - 1}, kMirrorNone, rotation, Pos{0, 0, 0});
    const i32 xs[2] = {target.x + std::min(0, far.x), target.x + std::max(0, far.x)};
    const i32 ys[2] = {target.y, target.y + far.y};
    const i32 zs[2] = {target.z + std::min(0, far.z), target.z + std::max(0, far.z)};
    i32 empty = 0;
    for (const i32 x : xs)
        for (const i32 y : ys)
            for (const i32 z : zs) {
                const u16 state = region.block(x, y, z);
                const u32 block = world::block_of(state);
                empty += world::is_air(state) || block == world::block_of(blk::kLava) || block == world::block_of(blk::kWater);
            }
    if (empty > fossil.max_empty_corners_allowed) return false;
    TemplatePlacer placer(region, work_);
    settings.processor_count = 0;
    settings.add(ft::ProcessorList{fossil.fossil_processors, fossil.fossil_processor_count});
    placer.place(pair.fossil, target, settings, random, 260);
    settings.processor_count = 0;
    settings.add(ft::ProcessorList{fossil.overlay_processors, fossil.overlay_processor_count});
    placer.place(pair.overlay, target, settings, random, 260);
    return true;
}

}  // namespace worldgen
