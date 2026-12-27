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
#include "worldgen/mobs.hpp"
#include "worldgen/names.hpp"
#include "worldgen/props.hpp"
#include "worldgen/samples.hpp"
#include "worldgen/shape.hpp"

#include PROTO_GEN_WORLDGEN_TEMPLATES_HPP
#include PROTO_GEN_WORLDGEN_TURNS_HPP

namespace worldgen {

namespace tpl = proto::gen::worldgen::tpl;
namespace turns = proto::gen::worldgen::structure;

namespace {

namespace blk = proto::gen::block;

const tpl::Block* blocks_of(const tpl::Palette& palette) {
    return reinterpret_cast<const tpl::Block*>(tpl::kBlockBytes.data()) + palette.first;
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

// StructureTemplate.placeEntities: the tag of an entity of a template, with where it comes to stand - `at` - and how it is turned
// by then (Entity.rotate, Entity.mirror). `from`: its place in the template; `block`: the block it is saved with, where that is
// now.
void entity_tag(const double (&from)[3], Pos block, float saved_yaw, float saved_pitch, bool hangs, std::span<const u8> entries,
                Pos position, u32 mirror, u32 rotation, Pos pivot, base::ByteBuf& tag, double (&at)[3]) {
    at[0] = from[0], at[2] = from[2];
    transform(at[0], at[2], mirror, rotation, pivot);
    at[0] += static_cast<double>(position.x);
    at[1] = from[1] + static_cast<double>(position.y);
    at[2] += static_cast<double>(position.z);
    const float angle = wrap_degrees(saved_yaw);
    float turned = angle;
    switch (rotation) {
        case kClockwise180: turned = angle + 180.0f; break;
        case kCounterclockwise90: turned = angle + 270.0f; break;
        case kClockwise90: turned = angle + 90.0f; break;
        default: break;
    }
    float mirrored = angle;
    switch (mirror) {
        case kMirrorFrontBack: mirrored = -angle; break;
        case kMirrorLeftRight: mirrored = 180.0f - angle; break;
        default: break;
    }
    const float yaw = turned + (mirrored - saved_yaw);
    const float pitch = std::clamp(std::fmod(saved_pitch, 360.0f), -90.0f, 90.0f);
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.put_raw(entries);
    w.begin_list("Pos", nbt::kDouble, 3);
    for (const double v : at) w.put_double(v);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(yaw);
    w.put_float(pitch);
    if (hangs) {
        const i32 where[3] = {block.x, block.y, block.z};
        w.put_int_array("block_pos", where);
    }
    w.end_compound();
}

// RuleTest.test, of a structure processor's rule: with the source of the block it is asked about.
bool rule_holds(const ft::Rule& rule, u32 state, i32 y, LegacyRandom& random) {
    // (Rules within rules draw as well: AllOfRuleTest, AnyOfRuleTest ask no further than they have to.)
    const auto each = [&](bool until) {
        for (i32 i = rule.a; i < rule.a + rule.b; ++i)
            if (rule_holds(ft::kRules[ft::kRuleLists[static_cast<u32>(i)]], state, y, random) == until) return true;
        return false;
    };
    switch (rule.op) {
        case ft::RuleOp::kRandomStateIn:
            return in_state_set(static_cast<u32>(rule.a), state) && random.next_float() < std::bit_cast<float>(rule.b);
        case ft::RuleOp::kNot: return !rule_holds(ft::kRules[static_cast<u32>(rule.a)], state, y, random);
        case ft::RuleOp::kAllOf: return !each(false);
        case ft::RuleOp::kAnyOf: return each(true);
        default: return test(rule, state, y);
    }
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
    void apply_rules(FeatureWork::TemplateBlock& b, const ft::Processor& p, Pos reference) {
        LegacyRandom own(position_seed(b.pos.x, b.pos.y, b.pos.z));
        for (u32 r = p.rules; r < p.rules + u32{p.rule_count}; ++r) {
            const ft::ProcessorRule& rule = ft::kProcessorRules[r];
            if (!rule_holds(ft::kRules[rule.input], b.state, b.pos.y, own)) continue;
            if (!rule_holds(ft::kRules[rule.location], region.block(b.pos.x, b.pos.y, b.pos.z), b.pos.y, own)) continue;
            if (rule.position != 0) {
                // AxisAlignedLinearPosTest, LinearPosTest: their draw whatever the distance, against a chance that grows with it
                // (Mth.inverseLerp, Mth.clampedLerp: in floats).
                const ft::PositionTest& test = ft::kPositionTests[rule.position - 1];
                const i32 along[3] = {b.pos.x - reference.x, b.pos.y - reference.y, b.pos.z - reference.z};
                const float distance = static_cast<float>(
                    test.axis < 3 ? std::abs(along[test.axis]) : std::abs(along[0]) + std::abs(along[1]) + std::abs(along[2]));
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
            return;
        }
    }

    // StructureProcessor.processBlock, one after the other: what becomes of a block, or nothing.
    bool process(FeatureWork::TemplateBlock& b, const TemplateSettings& s) {
        for (u32 i = 0; i < s.processor_count; ++i)
            if (!process(b, s.processor(i), s)) return false;
        return true;
    }
    bool process(FeatureWork::TemplateBlock& b, const ft::Processor& p, const TemplateSettings& s) {
        // (StructurePlaceSettings.getRandom(pos): the settings' source, or one of the block's place.)
        const auto drawn = [&](auto&& with) {
            if (s.random) return with(*s.random);
            LegacyRandom own(position_seed(b.pos.x, b.pos.y, b.pos.z));
            return with(own);
        };
        {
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
                    // GravityProcessor: on the ground of its column, as the terrain was made.
                    b.pos.y = java_add(java_add(region.height(p.set, b.pos.x, b.pos.z), p.number), b.local_y);
                    break;
            }
        }
        return true;
    }

    // CappedProcessor.finalizeProcessing: the processor it is over, block after block in an order drawn from the
    // world's seed and the template's place, until so many blocks were changed.
    void cap(const ft::Processor& p, Pos position, const TemplateSettings& s) {
        std::vector<FeatureWork::TemplateBlock>& blocks = work.template_blocks;
        if (blocks.empty()) return;
        LegacyRandom random = LegacyRandom(region.world().seed()).fork_positional().at(position.x, position.y, position.z);
        const i32 count = static_cast<i32>(blocks.size());
        const i32 most = std::min(p.set != 0 ? drawn(ft::kInts[p.set - 1u], random) : p.number, count);
        if (most < 1) return;
        std::vector<i32>& order = work.template_order;
        order.resize(blocks.size());
        for (i32 i = 0; i < count; ++i) order[static_cast<usize>(i)] = i;
        for (i32 i = count; i > 1; --i)
            std::swap(order[static_cast<usize>(i - 1)], order[static_cast<usize>(random.next_int(i))]);  // Util.toShuffledList
        const ft::Processor& of = ft::kProcessors[p.rules];
        i32 replaced = 0;
        for (i32 i = 0; i < count && replaced < most; ++i) {
            FeatureWork::TemplateBlock& block = blocks[static_cast<usize>(order[static_cast<usize>(i)])];
            FeatureWork::TemplateBlock altered = block;
            if (!process(altered, of, s) || altered == block) continue;
            block = altered;
            ++replaced;
        }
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
    void write_block_entity(const FeatureWork::TemplateBlock& b, FeatureRandom& random, bool keep_jigsaws) {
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
            if (UNLIKELY(keep_jigsaws) && made.kind == tpl::TagKind::kJigsaw) {
                w.put_raw({&tpl::kBytes[made.bytes], made.len});  // (as its file has it: its id is there)
                end_block_entity(w, "minecraft:jigsaw", b.pos);
                region.set_block_entity_tag(b.pos.x, b.pos.y, b.pos.z, {tag.data, tag.len});
                return;
            }
            if (made.kind != tpl::TagKind::kBlockEntity) return;  // (a tag no block entity reads: it stays as it was made)
            const i64 seed = made.draws ? random.next_long() : 0;
            w.put_raw({&tpl::kBytes[made.bytes], made.len});
            if (made.keeps && seed != 0) w.put_long("LootTableSeed", seed);
            w.put_string("id", tpl::kNames[made.name]);
            w.put_int("x", b.pos.x);
            w.put_int("y", b.pos.y);
            w.put_int("z", b.pos.z);
            w.end_compound();
        }
        region.set_block_entity_tag(b.pos.x, b.pos.y, b.pos.z, {tag.data, tag.len});
    }

    // StructureTemplate.placeEntities: each entity of the template whose block lies in the box, as
    // the tag it is to be made of - its own, where it comes to stand, and how it is turned by then
    // (Entity.rotate, Entity.mirror) - and, where the settings say so, what its finalizeSpawn makes of
    // it, of what it draws from the region's source (worldgen/mobs.hpp).
    void place_entities(const tpl::Template& t, Pos position, const TemplateSettings& s) {
        for (u32 i = t.entity; i < t.entity + u32{t.entities}; ++i) {
            const tpl::Entity& e = tpl::kEntities[i];
            const Pos local = transform(Pos{e.block_x, e.block_y, e.block_z}, s.mirror, s.rotation, s.pivot);
            const Pos block{local.x + position.x, local.y + position.y, local.z + position.z};
            if (s.boxed && !s.box.contains(block.x, block.y, block.z)) continue;
            base::ByteBuf& tag = work.tag;
            tag.len = 0;
            double stands[3];
            entity_tag({e.x, e.y, e.z}, block, e.yaw, e.pitch, e.block_pos, {&tpl::kBytes[e.bytes], e.len}, position, s.mirror,
                       s.rotation, s.pivot, tag, stands);
            // (Its blockPosition: the block it stands in, which is not the template's block it was saved with.)
            const Pos at{static_cast<i32>(std::floor(stands[0])), static_cast<i32>(std::floor(stands[1])),
                         static_cast<i32>(std::floor(stands[2]))};
            const u32 type = s.finalize_entities ? world::find_entity_type(tpl::kNames[e.id]) : world::kNoId;
            if (type == world::kNoId) {
                region.add_entity(at.x, at.z, {tag.data, tag.len});
            } else if (!add_spawned(region, type, {tag.data, tag.len}, at, {.has_bonus = e.spawn_bonus})) {
                trace_unported("finalizeSpawn of the entity (a word of the template tables)", e.id);
                region.note_unported_shapes(1);
            }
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
        for (u32 i = 0; i < s.processor_count; ++i) whole |= s.processor(i).op == ft::ProcessorOp::kCapped;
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
                                         0,
                                         made.y};
            if (!whole && s.boxed && !s.box.contains(b.pos.x, b.pos.y, b.pos.z)) continue;
            if (!process(b, s)) continue;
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
            if (s.processor(i).op == ft::ProcessorOp::kCapped) cap(s.processor(i), position, s);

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
            if (b.tagged) write_block_entity(b, random, s.keep_jigsaws);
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
                region.told(p.x, p.y, p.z, made);  // "level.updateNeighborsAt(blockPos, newState.getBlock())"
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
u32 template_count() { return std::size(tpl::kTemplates); }
// (A pool names a template there is no file of: it has a row, and no palette - StructureTemplateManager.get finds none.)
bool has_template(u32 id) { return tpl::kTemplates[id].palettes != 0; }
u32 find_template(std::string_view name) {
    for (u32 id = 0; id < template_count(); ++id)
        if (is_named(tpl::kTemplates[id].name, name)) return has_template(id) ? id : ~0u;
    return ~0u;
}
u16 template_word(std::string_view word) {
    for (usize i = 0; i < std::size(tpl::kNames); ++i)
        if (tpl::kNames[i] == word) return static_cast<u16>(i);
    return 0xFFFF;
}

void take_template(u32 id, LooseTemplate& out) {
    const tpl::Template& t = tpl::kTemplates[id];
    out = {};
    out.size = {t.size_x, t.size_y, t.size_z};
    std::vector<i32> tag_at;  // by a tag's number in the template
    out.palettes.resize(t.palettes);
    for (u32 p = 0; p < t.palettes; ++p) {
        const tpl::Palette& palette = tpl::kPalettes[t.palette + p];
        const tpl::Block* const of = blocks_of(palette);
        out.palettes[p].reserve(palette.count);
        for (u32 i = 0; i < palette.count; ++i) {
            LooseTemplate::Block b{{of[i].x, of[i].y, of[i].z}, of[i].state, -1};
            if (const u32 number = of[i].tag; number != 0) {
                if (tag_at.size() < number) tag_at.resize(number, -1);
                if (tag_at[number - 1] < 0) {
                    tag_at[number - 1] = static_cast<i32>(out.tags.size());
                    const tpl::Tag& made = tpl::kTags[t.tag + number - 1];
                    base::ByteBuf tag;
                    nbt::Writer w(tag);
                    w.root(nbt::kCompound);
                    w.put_raw({&tpl::kBytes[made.bytes], made.len});
                    if (made.kind == tpl::TagKind::kBlockEntity) w.put_string("id", tpl::kNames[made.name]);
                    w.end_compound();
                    out.tags.push_back({tag.data, tag.data + tag.len});
                }
                b.tag = tag_at[number - 1];
            }
            out.palettes[p].push_back(b);
        }
    }
    for (u32 i = t.entity; i < t.entity + u32{t.entities}; ++i) {
        const tpl::Entity& e = tpl::kEntities[i];
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_raw({&tpl::kBytes[e.bytes], e.len});
        // (Where it stood as it was saved, the tables do not say: whoever places it says where it is.)
        w.begin_list("Rotation", nbt::kFloat, 2);
        w.put_float(e.yaw);
        w.put_float(e.pitch);
        if (e.block_pos) {
            const i32 at[3] = {e.block_x, e.block_y, e.block_z};
            w.put_int_array("block_pos", at);
        }
        w.end_compound();
        out.entities.push_back({e.x, e.y, e.z, {e.block_x, e.block_y, e.block_z}, {tag.data, tag.data + tag.len}});
    }
}

bool template_entity_tag(const LooseTemplate::Entity& e, Pos position, u32 mirror, u32 rotation, Pos pivot, base::ByteBuf& tag,
                         Pos& block, double at[3]) {
    nbt::Doc doc;
    if (doc.parse(e.tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
        return false;
    // "tag.put("Pos", ...); tag.remove("UUID"); if (tag.contains("block_pos")) tag.store("block_pos", ...)" - and its Rotation,
    // which its load reads and entity.rotate, entity.mirror turn. Who rode it stays behind: "EntityType.create(input, level,
    // request)" ends in entity.load(input), and Passengers is loadEntityRecursive's to read.
    base::ByteBuf entries;
    nbt::Writer w(entries);
    for (const nbt::Tag t : doc.root().entries())
        if (const std::string_view name = t.name();
            name != "Pos" && name != "UUID" && name != "Rotation" && name != "block_pos" && name != "Passengers")
            w.put_raw(name, t.type, t.bytes());
    float turned[2] = {0.0f, 0.0f};
    if (const nbt::Tag as_saved = doc.root().get("Rotation"); as_saved.type == nbt::kList && as_saved.size() >= 2) {
        u32 i = 0;
        for (const nbt::Tag v : as_saved.elements()) {
            if (i == 2) break;
            // (Entity.setYRot, setXRot: "if (!Float.isFinite(yRot)) ... Invalid entity rotation ..., discarding")
            if (const float degrees = v.numeric() ? v.as_float() : 0.0f; std::isfinite(degrees)) turned[i] = degrees;
            ++i;
        }
    }
    const Pos local = transform(e.block, mirror, rotation, pivot);
    block = {java_add(local.x, position.x), java_add(local.y, position.y), java_add(local.z, position.z)};
    double stands[3];
    entity_tag({e.x, e.y, e.z}, block, turned[0], turned[1], static_cast<bool>(doc.root().get("block_pos")),
               {entries.data, entries.len}, position, mirror, rotation, pivot, tag, stands);
    std::copy_n(stands, 3, at);
    return true;
}

namespace {

// The jigsaws of a template that stands at the origin, turned one way: some three among its hundreds of blocks. A start asks
// for those of every template of a pool, turned every way, again for each jigsaw it follows - to look through all the blocks for
// them each time was half of what starting structures cost.
std::vector<TemplateJigsaw> find_jigsaws(u32 id, u32 rotation) {
    std::vector<TemplateJigsaw> out;
    const tpl::Template& t = tpl::kTemplates[id];
    if (t.palettes == 0) return out;
    // (A piece of a jigsaw has one palette: gen_jigsaw.py holds every template of a pool to that.)
    const tpl::Palette& palette = tpl::kPalettes[t.palette];
    const tpl::Block* const of = blocks_of(palette);
    for (u32 i = 0; i < palette.count; ++i) {
        if (of[i].tag == 0) continue;
        const tpl::Tag& tag = tpl::kTags[t.tag + of[i].tag - 1];
        if (tag.kind != tpl::TagKind::kJigsaw) continue;
        const tpl::Jigsaw& j = tpl::kJigsaws[tag.jigsaw];
        out.push_back({transform(Pos{of[i].x, of[i].y, of[i].z}, kMirrorNone, rotation, Pos{0, 0, 0}),
                       turned_state(of[i].state, kMirrorNone, rotation), j.name, j.target, j.pool, j.rollable,
                       j.placement_priority, j.selection_priority});
    }
    return out;
}

}  // namespace

void template_jigsaws(u32 id, Pos position, u32 rotation, std::vector<TemplateJigsaw>& out) {
    // (A thread's own, a template's when it first comes to it - and of the templates there are: a data pack's come before any
    // thread has asked, but in a test.)
    struct Found {
        bool known = false;
        std::vector<TemplateJigsaw> jigsaws;
    };
    thread_local std::vector<Found> found;
    thread_local const tpl::Template* of = nullptr;
    if (UNLIKELY(of != tpl::kTemplates.data())) {
        of = tpl::kTemplates.data();
        found.clear();
        found.resize(usize{template_count()} * 4);
    }
    Found& f = found[usize{id} * 4 + rotation];
    if (!f.known) {
        f.jigsaws = find_jigsaws(id, rotation);
        f.known = true;
    }
    const usize first = out.size();
    out.insert(out.end(), f.jigsaws.begin(), f.jigsaws.end());
    for (usize i = first; i < out.size(); ++i) {
        Pos& at = out[i].pos;
        at = {position.x + at.x, position.y + at.y, position.z + at.z};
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
    const u32 id = pick_weighted(ft::kTemplateEntries.data(), feature.entries, feature.entry_count, feature.total_weight, random);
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
    settings.no_processors();
    settings.add(ft::ProcessorList{fossil.fossil_processors, fossil.fossil_processor_count});
    placer.place(pair.fossil, target, settings, random, 260);
    settings.no_processors();
    settings.add(ft::ProcessorList{fossil.overlay_processors, fossil.overlay_processor_count});
    placer.place(pair.overlay, target, settings, random, 260);
    return true;
}

}  // namespace worldgen
