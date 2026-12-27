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

#include "base/live.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "worldgen/mobs.hpp"
#include "worldgen/names.hpp"
#include "worldgen/props.hpp"
#include "worldgen/rules.hpp"
#include "worldgen/samples.hpp"
#include "worldgen/shape.hpp"
#include "worldgen/template_view.hpp"

#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_WORLDGEN_TURNS_HPP

namespace worldgen {

namespace turns = proto::gen::worldgen::structure;

namespace {

namespace blk = proto::gen::block;
namespace be_type = proto::gen::block_entity_type;

// StructurePlaceSettings.getRandomPalette: one of the template's palettes, by the settings' source -
// or one made of the template's place.
const tpl::Palette& draw_palette(const TemplateView& t, Pos position, const TemplateSettings& s) {
    const i32 count = static_cast<i32>(t.palettes.size());
    const i32 pick =
        s.random ? s.random->next_int(count) : LegacyRandom(position_seed(position.x, position.y, position.z)).next_int(count);
    return t.palettes[static_cast<usize>(pick)];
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
    const TemplateView& of;
    bool merged = false;  // apply_rules: what the block had was added to where it lies (see cap)

    using Block = FeatureWork::TemplateBlock;

    // The entries of what a block carries.
    std::span<const u8> entries_of(const Block& b) const {
        if (b.tag == 0) return {};
        if (b.tag & Block::kMade) return work.template_tags[b.tag & ~Block::kMade];
        return of.bytes_of(of.tag(b.tag));
    }
    // ...as a compound, and of one that a rule gave its loot, that.
    void whole_tag(const Block& b, base::ByteBuf& out) const {
        nbt::Writer w(out);
        w.root(nbt::kCompound);
        w.put_raw(entries_of(b));
        if (b.loot != 0) {
            w.put_string("LootTable", ft::kLootTables[b.loot]);
            w.put_long("LootTableSeed", b.loot_seed);
        }
        w.end_compound();
    }
    // The entries of a compound without some, as the tag that a block carries from now on.
    u32 made_of(std::span<const u8> compound, bool without_loot) {
        nbt::Doc doc;
        base::ByteBuf entries;
        nbt::Writer w(entries);
        if (doc.parse(compound, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            for (const nbt::Tag e : doc.root().entries())
                if (!without_loot || (e.name() != "LootTable" && e.name() != "LootTableSeed"))
                    w.put_raw(e.name(), e.type, e.bytes());
        if (!doc.root().get("components")) w.begin_compound("components"), w.end_compound();  // (as every block entity says)
        work.template_tags.emplace_back(entries.data, entries.data + entries.len);
        return static_cast<u32>(work.template_tags.size() - 1) | Block::kMade;
    }

    // RuleBlockEntityModifier.apply, of what a block carries.
    void give(Block& b, const ft::ProcessorRule& rule, LegacyRandom& own) {
        if (rule.loot_table != 0) {  // AppendLoot: a table, and a seed off the same source
            if (UNLIKELY(b.tag != 0)) {
                base::ByteBuf had;
                b.loot = 0;
                whole_tag(b, had);
                b.tag = made_of({had.data, had.len}, true);
            }
            b.loot = rule.loot_table;
            b.loot_seed = own.next_long();
        } else if (rule.gives == ft::Gives::kNothing) {  // Clear
            b.tag = 0, b.loot = 0;
        } else if (rule.gives == ft::Gives::kData) {  // AppendStatic
            merged = b.tagged;                        // "existingTag == null ? tag.copy() : existingTag.merge(tag)"
            base::ByteBuf had, more, both;
            whole_tag(b, had);
            nbt::Writer w(more);
            w.root(nbt::kCompound);
            w.put_raw({reinterpret_cast<const u8*>(rule.data.data()), rule.data.size()});
            w.end_compound();
            nbt::Doc into, from;
            if (into.parse({had.data, had.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
                from.parse({more.data, more.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                return;
            nbt::Writer(both).root(nbt::kCompound);
            nbt::merge(into.root(), from.root(), both);
            b.tag = made_of({both.data, both.len}, false), b.loot = 0;
        } else {
            return;  // Passthrough
        }
        b.tagged = true;
    }

    // RuleProcessor.processBlock: the first rule that holds - for the block as it is, and for what is
    // in the world there - says what the block becomes. Its source is one made of the block's place.
    void apply_rules(FeatureWork::TemplateBlock& b, const ft::Processor& p, Pos reference) {
        LegacyRandom own(position_seed(b.pos.x, b.pos.y, b.pos.z));
        for (u32 r = p.rules; r < p.rules + u32{p.rule_count}; ++r) {
            const ft::ProcessorRule& rule = ft::kProcessorRules[r];
            if (!rule_holds(region, ft::kRules[rule.input], b.state, b.pos.y, own)) continue;
            if (!rule_holds(region, ft::kRules[rule.location], region.block(b.pos.x, b.pos.y, b.pos.z), b.pos.y, own)) continue;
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
            give(b, rule, own);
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
                    if (b.tag == 0 || b.tag & Block::kMade || of.tag(b.tag).kind != tpl::TagKind::kJigsaw) break;
                    const u16 becomes = of.jigsaws[of.tag(b.tag).jigsaw].state;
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
        const ft::Processor& over = ft::kProcessors[p.rules];
        i32 replaced = 0;
        for (i32 i = 0; i < count && replaced < most; ++i) {
            FeatureWork::TemplateBlock& block = blocks[static_cast<usize>(order[static_cast<usize>(i)])];
            FeatureWork::TemplateBlock altered = block;
            merged = false;
            if (!process(altered, over, s)) continue;
            // (AppendStatic adds to the compound that the block has: both have it from then on, whether that counts or not.)
            if (merged) block.tag = altered.tag, block.loot = altered.loot, block.loot_seed = altered.loot_seed;
            if (altered == block) continue;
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

    // What the block entity of a template's block reads (BlockEntity.loadWithComponents), which is what it saves: for the block
    // it is in the end, whichever the template had there. A container draws a seed for its loot, and keeps it where its tag
    // names a loot table.
    void write_block_entity(const Block& b, FeatureRandom& random) {
        if (!region.block_entity(b.pos.x, b.pos.y, b.pos.z)) return;  // (the state has none)
        const u32 type = world::block_info_of(b.state).block_entity;
        if (type == be_type::kPiston) return;  // (MovingPistonBlock.newBlockEntity: null)
        const bool draws = draws_loot(type);
        const i64 seed = draws ? random.next_long() : 0;
        base::ByteBuf& tag = work.tag;
        tag.len = 0;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        const tpl::Tag* const own = b.tag != 0 && !(b.tag & Block::kMade) ? &of.tag(b.tag) : nullptr;
        bool keeps = b.loot != 0;
        if (LIKELY(own && own->draws == draws)) {
            w.put_raw(entries_of(b));
            keeps |= own->keeps;
        } else if (b.tag != 0) {
            // (Of a tag that was not made for a block entity of this kind: whether it names a table, and what seed it has.)
            nbt::Doc doc;
            base::ByteBuf had;
            nbt::Writer as_was(had);
            as_was.root(nbt::kCompound);
            as_was.put_raw(entries_of(b));
            as_was.end_compound();
            if (doc.parse({had.data, had.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
                for (const nbt::Tag e : doc.root().entries()) {
                    keeps |= e.name() == "LootTable" && e.type == nbt::kString;
                    if (!draws || e.name() != "LootTableSeed") w.put_raw(e.name(), e.type, e.bytes());
                }
        }
        if (b.loot != 0) w.put_string("LootTable", ft::kLootTables[b.loot]);
        if (const i64 kept = draws ? seed : b.loot != 0 ? b.loot_seed : 0; keeps && kept != 0) w.put_long("LootTableSeed", kept);
        if (b.tag == 0 || (own && own->kind != tpl::TagKind::kBlockEntity)) {
            end_block_entity(w, world::block_entity_type_name(type), b.pos);
        } else {  // (a block entity's own has its components as they were saved, if it said any)
            w.put_string("id", world::block_entity_type_name(type));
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
    void place_entities(Pos position, const TemplateSettings& s) {
        for (const tpl::Entity& e : of.entities) {
            const Pos local = transform(Pos{e.block_x, e.block_y, e.block_z}, s.mirror, s.rotation, s.pivot);
            const Pos block{local.x + position.x, local.y + position.y, local.z + position.z};
            if (s.boxed && !s.box.contains(block.x, block.y, block.z)) continue;
            base::ByteBuf& tag = work.tag;
            tag.len = 0;
            double stands[3];
            entity_tag({e.x, e.y, e.z}, block, e.yaw, e.pitch, e.block_pos, of.bytes_of(e), position, s.mirror, s.rotation,
                       s.pivot, tag, stands);
            // (Its blockPosition: the block it stands in, which is not the template's block it was saved with.)
            const Pos at{static_cast<i32>(std::floor(stands[0])), static_cast<i32>(std::floor(stands[1])),
                         static_cast<i32>(std::floor(stands[2]))};
            const u32 type = s.finalize_entities ? world::find_entity_type(of.names[e.id]) : world::kNoId;
            if (type == world::kNoId) {
                region.add_entity(at.x, at.z, {tag.data, tag.len});
            } else if (!add_spawned(region, type, {tag.data, tag.len}, at, {.has_bonus = e.spawn_bonus})) {
                trace_unported("finalizeSpawn of the entity (a word of the template tables)", e.id);
                region.note_unported_shapes(1);
            }
        }
    }

    // StructureTemplate.placeInWorld
    bool place(Pos position, const TemplateSettings& s, FeatureRandom& random, u32 flags) {
        if (of.palettes.empty()) return false;
        const tpl::Palette& palette = draw_palette(of, position, s);
        if ((palette.count == 0 && (s.ignore_entities || of.entities.empty())) || of.size.x < 1 || of.size.y < 1 || of.size.z < 1)
            return false;
        // processBlockInfos: every block of the palette through the processors, before one is set -
        // of the blocks in the box only, unless a processor looks at the whole piece.
        bool whole = false;
        for (u32 i = 0; i < s.processor_count; ++i) whole |= s.processor(i).op == ft::ProcessorOp::kCapped;
        std::vector<FeatureWork::TemplateBlock>& blocks = work.template_blocks;
        blocks.clear();
        work.template_tags.clear();
        u64 unported = 0;
        of.each_block(palette, [&](Pos at, u16 state, u32 tag) {
            const Pos local = transform(at, s.mirror, s.rotation, s.pivot);
            Block b{{position.x + local.x, position.y + local.y, position.z + local.z}, state, tag, tag != 0, 0, 0, at.y};
            if (!whole && s.boxed && !s.box.contains(b.pos.x, b.pos.y, b.pos.z)) return;
            if (process(b, s)) blocks.push_back(b);
        });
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
                const u16 made = update_from_neighbour_shapes(region, state, p.x, p.y, p.z);
                if (made != state) region.set_block(p.x, p.y, p.z, made, (flags & ~1u) | 16);
                region.told(p.x, p.y, p.z, made);  // "level.updateNeighborsAt(blockPos, newState.getBlock())"
            }
        }
        if (unported) region.note_unported_shapes(unported);
        if (!s.ignore_entities) place_entities(position, s);
        return true;
    }
};

}  // namespace

LIVE_TABLE constinit const PackTemplates* pack_templates = nullptr;

PackTemplates::PackTemplates(u32 slots, u32 pools)
    : slots_(std::make_unique<std::atomic<const LoadedTemplate*>[]>(slots)),
      pool_sizes_(std::make_unique<std::atomic<i32>[]>(pools)),
      count_(slots) {
    for (u32 i = 0; i < pools; ++i) pool_sizes_[i].store(kUnknown, std::memory_order_relaxed);
}
PackTemplates::~PackTemplates() {
    for (u32 i = 0; i < count_; ++i) delete slots_[i].load(std::memory_order_relaxed);
}
const LoadedTemplate& PackTemplates::fill(u32 slot) const {
    std::unique_ptr<const LoadedTemplate> made = load(slot);
    const LoadedTemplate* there = nullptr;
    if (slots_[slot].compare_exchange_strong(there, made.get(), std::memory_order_acq_rel, std::memory_order_acquire))
        return *made.release();
    return *there;  // (somebody was first)
}

namespace {
TemplateView of_the_tables(const tpl::Template& t) {
    if (t.palettes == 0) return {};  // (a pool names a template there is no file of)
    return {.size = {t.size_x, t.size_y, t.size_z},
            .palettes = {&tpl::kPalettes[t.palette], t.palettes},
            .entities = {tpl::kEntities.data() + t.entity, t.entities},
            .blocks = reinterpret_cast<const tpl::Block*>(tpl::kBlockBytes.data()),
            .tags = tpl::kTags.data() + t.tag,
            .jigsaws = tpl::kJigsaws.data(),
            .bytes = tpl::kBytes.data(),
            .names = tpl::kNames.data()};
}
}  // namespace

TemplateView view_of(u32 id) {
    const tpl::Template& t = tpl::kTemplates[id];
    return LIKELY(t.palettes != 0 || t.palette == 0) ? of_the_tables(t) : pack_templates->get(t.palette - 1).view;
}
TemplateView view_of_the_jars(u32 id) { return of_the_tables(tpl::jar::kTemplates[id]); }

Pos template_size(u32 id) {
    const tpl::Template& t = tpl::kTemplates[id];
    if (UNLIKELY(t.palettes == 0)) return view_of(id).size;
    return {t.size_x, t.size_y, t.size_z};
}

// RandomizableContainerBlockEntity's classes, and DecoratedPotBlockEntity.
bool draws_loot(u32 type) {
    return type == be_type::kChest || type == be_type::kTrappedChest || type == be_type::kBarrel || type == be_type::kDispenser ||
           type == be_type::kDropper || type == be_type::kHopper || type == be_type::kShulkerBox || type == be_type::kCrafter ||
           type == be_type::kDecoratedPot;
}

std::string_view template_name(u32 id) { return tpl::kTemplates[id].name; }
// (Of the jar's alone: what packs have by these names is server/templates.hpp's to know.)
u32 template_count() { return std::size(tpl::jar::kTemplates); }
bool has_template(u32 id) { return tpl::jar::kTemplates[id].palettes != 0; }
u32 find_template(std::string_view name) {
    for (u32 id = 0; id < template_count(); ++id)
        if (is_named(tpl::jar::kTemplates[id].name, name)) return has_template(id) ? id : ~0u;
    return ~0u;
}

void take_template(u32 id, LooseTemplate& out) {
    const TemplateView t = view_of_the_jars(id);
    out = {};
    out.size = t.size;
    std::vector<i32> tag_at;  // by a tag's number in the template
    for (const tpl::Palette& palette : t.palettes) {
        std::vector<LooseTemplate::Block>& blocks = out.palettes.emplace_back();
        blocks.reserve(palette.count);
        t.each_block(palette, [&](Pos at, u16 state, u32 number) {
            LooseTemplate::Block b{at, state, -1};
            if (number != 0) {
                if (tag_at.size() < number) tag_at.resize(number, -1);
                if (tag_at[number - 1] < 0) {
                    tag_at[number - 1] = static_cast<i32>(out.tags.size());
                    const tpl::Tag& made = t.tag(number);
                    base::ByteBuf tag;
                    nbt::Writer w(tag);
                    w.root(nbt::kCompound);
                    w.put_raw(t.bytes_of(made));
                    if (made.kind == tpl::TagKind::kBlockEntity) w.put_string("id", t.names[made.name]);
                    w.end_compound();
                    out.tags.push_back({tag.data, tag.data + tag.len});
                }
                b.tag = tag_at[number - 1];
            }
            blocks.push_back(b);
        });
    }
    for (const tpl::Entity& e : t.entities) {
        base::ByteBuf tag;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_raw(t.bytes_of(e));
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

bool read_template_entity(const LooseTemplate::Entity& e, TemplateEntity& out) {
    nbt::Doc doc;
    if (doc.parse(e.tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
        return false;
    // "tag.put("Pos", ...); tag.remove("UUID"); if (tag.contains("block_pos")) tag.store("block_pos", ...)" - and its Rotation,
    // which its load reads and entity.rotate, entity.mirror turn. Who rode it stays behind: "EntityType.create(input, level,
    // request)" ends in entity.load(input), and Passengers is loadEntityRecursive's to read.
    nbt::Writer w(out.entries);
    for (const nbt::Tag t : doc.root().entries())
        if (const std::string_view name = t.name();
            name != "Pos" && name != "UUID" && name != "Rotation" && name != "block_pos" && name != "Passengers")
            w.put_raw(name, t.type, t.bytes());
    if (const nbt::Tag id = doc.root().get("id"); id.type == nbt::kString)
        out.id = id.str().find(':') == std::string_view::npos ? "minecraft:" + std::string(id.str()) : std::string(id.str());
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
    out.yaw = turned[0], out.pitch = turned[1];
    out.hangs = static_cast<bool>(doc.root().get("block_pos"));
    out.bonus = has_spawn_bonus(doc.root());
    return true;
}

bool template_entity_tag(const LooseTemplate::Entity& e, Pos position, u32 mirror, u32 rotation, Pos pivot, base::ByteBuf& tag,
                         Pos& block, double at[3]) {
    TemplateEntity its;
    if (!read_template_entity(e, its)) return false;
    const Pos local = transform(e.block, mirror, rotation, pivot);
    block = {java_add(local.x, position.x), java_add(local.y, position.y), java_add(local.z, position.z)};
    double stands[3];
    entity_tag({e.x, e.y, e.z}, block, its.yaw, its.pitch, its.hangs, {its.entries.data, its.entries.len}, position, mirror,
               rotation, pivot, tag, stands);
    std::copy_n(stands, 3, at);
    return true;
}

namespace {

// FNV-1a: names that are not the same are told apart by this in all but one of some billions, and then by their letters. (Never
// nought, which is no name.)
u32 hash_of(std::string_view name) {
    u32 h = 0x811c9dc5u;
    for (const char c : name) h = (h ^ static_cast<u8>(c)) * 0x01000193u;
    return h != 0 ? h : 1;
}

// The jigsaws of a palette: some three among its hundreds of blocks. A start asks for those of every template of a pool, turned
// every way, again for each jigsaw it follows - to look through all the blocks for them each time was half of what starting
// structures cost. `pool_of`: the word of the tables that a pool's name is, by the row's.
template <class F>
TurnedJigsaws turned(const TemplateView& t, const tpl::Palette& palette, F&& pool_of) {
    TurnedJigsaws out;
    std::vector<const tpl::Jigsaw*> rows;
    t.each_block(palette, [&](Pos at, u16 state, u32 tag) {
        if (tag == 0 || t.tag(tag).kind != tpl::TagKind::kJigsaw) return;
        const tpl::Jigsaw& j = t.jigsaws[t.tag(tag).jigsaw];
        TemplateJigsaw made;
        made.pool = pool_of(j.pool);
        made.placement_priority = j.placement_priority, made.selection_priority = j.selection_priority;
        made.name = hash_of(t.names[j.name]), made.target = hash_of(t.names[j.target]);
        for (u32 rotation = 0; rotation < 4; ++rotation) {
            made.pos = transform(at, kMirrorNone, rotation, Pos{0, 0, 0});
            made.state = turned_state(state, kMirrorNone, rotation);
            out.by_rotation[rotation].push_back(made);
        }
        rows.push_back(&j);
    });
    out.words.reserve(rows.size());
    for (usize i = 0; i < rows.size(); ++i) {
        out.words.push_back({t.names[rows[i]->name], t.names[rows[i]->target], rows[i]->rollable});
        for (std::vector<TemplateJigsaw>& its : out.by_rotation) its[i].words = &out.words[i];
    }
    return out;
}

}  // namespace

void turn_jigsaws(LoadedTemplate& t, const std::unordered_map<std::string_view, u16>& words) {
    t.turned.reserve(t.palettes.size());
    for (const tpl::Palette& palette : t.palettes)
        t.turned.push_back(turned(t.view, palette, [&](u16 pool) {
            const auto known = words.find(t.names[pool]);
            return known != words.end() ? known->second : u16{0xFFFF};
        }));
}

void template_jigsaws(u32 id, Pos position, u32 rotation, std::vector<TemplateJigsaw>& out) {
    const tpl::Template& row = tpl::kTemplates[id];
    std::span<const TurnedJigsaws> all;
    if (LIKELY(row.palettes != 0)) {
        // One of the jar's: a thread's own, when it first comes to it. (They and their words are the same with any pack.)
        thread_local std::vector<std::vector<TurnedJigsaws>> found(std::size(tpl::jar::kTemplates));
        std::vector<TurnedJigsaws>& its = found[id];
        if (UNLIKELY(its.empty())) {
            const TemplateView t = view_of_the_jars(id);
            for (const tpl::Palette& palette : t.palettes) its.push_back(turned(t, palette, [](u16 pool) { return pool; }));
        }
        all = its;
    } else if (row.palette != 0) {
        all = pack_templates->get(row.palette - 1).turned;
    }
    if (all.empty()) return;
    // StructurePlaceSettings.getRandomPalette: by the place they are asked at. (The jar's that are pieces have one each.)
    usize palette = 0;
    if (UNLIKELY(all.size() > 1))
        palette = static_cast<usize>(
            LegacyRandom(position_seed(position.x, position.y, position.z)).next_int(static_cast<i32>(all.size())));
    const std::vector<TemplateJigsaw>& its = all[palette].by_rotation[rotation];
    const usize first = out.size();
    out.insert(out.end(), its.begin(), its.end());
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
    const Pos size = template_size(id);
    const Pos a = transform(Pos{0, 0, 0}, mirror, rotation, pivot);
    const Pos b = transform(Pos{size.x - 1, size.y - 1, size.z - 1}, mirror, rotation, pivot);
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
    return place(view_of(id), position, settings, random, flags);
}
bool TemplatePlacer::place(const TemplateView& of, Pos position, const TemplateSettings& settings, FeatureRandom& random,
                           u32 flags) {
    Placer placer{region_, work_, of};
    return placer.place(position, settings, random, flags);
}

u32 TemplatePlacer::marker_count(u32 id, Pos position, const TemplateSettings& s) {
    const TemplateView t = view_of(id);
    work_.template_marks.clear();
    work_.template_words.clear();
    if (t.palettes.empty()) return 0;
    t.each_block(draw_palette(t, position, s), [&](Pos from, u16, u32 tag) {
        if (tag == 0 || t.tag(tag).kind != tpl::TagKind::kMarker) return;
        const Pos local = transform(from, s.mirror, s.rotation, s.pivot);
        const Pos at{position.x + local.x, position.y + local.y, position.z + local.z};
        if (s.boxed && !s.box.contains(at.x, at.y, at.z)) return;
        work_.template_marks.push_back(at);
        work_.template_words.push_back(t.names[t.tag(tag).name]);
    });
    return static_cast<u32>(work_.template_marks.size());
}

void TemplatePlacer::replace_jigsaws(u32 id, Pos position, const TemplateSettings& s) {
    const TemplateView t = view_of(id);
    if (t.palettes.empty()) return;
    t.each_block(draw_palette(t, position, s), [&](Pos from, u16, u32 tag) {
        if (tag == 0 || t.tag(tag).kind != tpl::TagKind::kJigsaw) return;
        const Pos local = transform(from, s.mirror, s.rotation, s.pivot);
        const Pos at{position.x + local.x, position.y + local.y, position.z + local.z};
        if (s.boxed && !s.box.contains(at.x, at.y, at.z)) return;
        // (A tag that names no state: air - TemplateStructurePiece.postProcess goes on with what it had.)
        const u16 becomes = t.jigsaws[t.tag(tag).jigsaw].state;
        region_.set_block(at.x, at.y, at.z, becomes == 0xFFFF ? world::kAir : becomes, 3);
    });
}

// What a template of that number costs a feature that places it (Region::pay): its blocks, each of which goes through these
// processors. (A pack's own may have a million of them, and be placed as often as a file says.)
static bool pay_for(Region& region, u32 id, u32 processors, u32 count) {
    const TemplateView t = view_of(id);
    i64 blocks = 0, each = 24;  // (a block that is processed, set, and fitted to those beside it)
    for (const tpl::Palette& palette : t.palettes) blocks = std::max(blocks, i64{palette.count});
    for (u32 i = processors; i < processors + count; ++i) each += 8 + 8 * i64{ft::kProcessors[i].rule_count};
    return region.pay(100 + blocks * each + static_cast<i64>(t.entities.size()) * 256);
}

// TemplateFeature: one of its templates, turned one of four ways - or one of those that its entry names -, with the middle of
// its floor at the origin.
bool Decorator::place_template(const ft::TemplateFeature& feature, FeatureRandom& random, Pos origin) {
    // (WeightedList.getRandomOrThrow, Util.getRandom: of nothing there is none, and vanilla throws.)
    if (UNLIKELY(feature.total_weight == 0)) return region_.stop(), false;
    const u32 entry =
        pick_weighted(ft::kTemplateEntries.data(), feature.entries, feature.entry_count, feature.total_weight, random);
    const u32 id = entry & 0xFFFF;
    const u8* const ways = entry >> 16 ? &ft::kTemplateRotations[entry >> 16] : nullptr;
    if (UNLIKELY(ways && *ways == 0)) return region_.stop(), false;
    const i32 way = random.next_int(ways ? *ways : 4);  // Util.getRandom(entry.rotations()): all four, by ordinal
    const u32 rotation = ways ? ways[1 + way] : static_cast<u32>(way);
    if (!pay_for(region_, id, feature.processors, feature.processor_count)) return false;
    const Pos size = template_size(id);
    // getRotatedOffset: half the template's size to the west and half to the north, as the template is turned.
    const Pos offset = transform(Pos{-(size.x / 2), 0, -(size.z / 2)}, kMirrorNone, rotation, Pos{0, 0, 0});
    TemplateSettings settings;
    settings.rotation = rotation;
    settings.random = &random;
    settings.add(ft::ProcessorList{feature.processors, feature.processor_count});
    const Pos at{origin.x + offset.x, origin.y, origin.z + offset.z};
    settings.reference = at;
    return TemplatePlacer(region_, work_).place(id, at, settings, random, 3);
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
    if (!pay_for(region, pair.fossil, fossil.fossil_processors, fossil.fossil_processor_count) ||
        !pay_for(region, pair.overlay, fossil.overlay_processors, fossil.overlay_processor_count))
        return false;
    TemplatePlacer placer(region, work_);
    settings.reference = target;  // (placeInWorld's second place: a rule that goes by the distance measures from there)
    settings.no_processors();
    settings.add(ft::ProcessorList{fossil.fossil_processors, fossil.fossil_processor_count});
    placer.place(pair.fossil, target, settings, random, 260);
    settings.no_processors();
    settings.add(ft::ProcessorList{fossil.overlay_processors, fossil.overlay_processor_count});
    placer.place(pair.overlay, target, settings, random, 260);
    return true;
}

}  // namespace worldgen
