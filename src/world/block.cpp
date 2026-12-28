// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/block.hpp"

#include <algorithm>
#include <array>

#include PROTO_GEN_BLOCK_TABLES_HPP
#include PROTO_GEN_COMMAND_DATA_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace world {

namespace gen = proto::gen;

static_assert(std::size(gen::kBlocks) == state::kBlockCount);
static_assert(std::size(gen::kCollisionFirst) == state::kCollisionShapes + 1);
// kStepX/Y/Z and opposite() assume this order (a pair of opposite directions differs in bit 0).
static_assert(kDown == 0 && kUp == 1 && kNorth == 2 && kSouth == 3 && kWest == 4 && kEast == 5);

u32 block_of(BlockState s) { return state::block_of(s); }

const BlockInfo& block_info(u32 block) {
    DCHECK(block < std::size(gen::kBlocks));
    return gen::kBlocks[block];
}

std::string_view block_name(u32 block) { return block < std::size(gen::kBlockNames) ? gen::kBlockNames[block] : "?"; }

u32 item_count() { return static_cast<u32>(std::size(gen::kItems)); }

const ItemInfo& item_info(u32 item) {
    DCHECK(item < std::size(gen::kItems));
    return gen::kItems[item];
}

// ---- by name

namespace {
namespace cmd = gen::command;
static_assert(std::size(cmd::kBlockPropertyFirst) == state::kBlockCount + 1);
static_assert(std::size(cmd::kBlocksByName) == state::kBlockCount && std::size(cmd::kItems) == std::size(gen::kItems));
static_assert(std::size(cmd::kEntityTypesByName) == gen::entity_type::kCount);

// `order`: ids sorted by the name `name_of` gives them.
template <usize N, class NameOf>
u32 find_by_name(const unsigned short (&order)[N], std::string_view name, NameOf&& name_of) {
    usize lo = 0, hi = N;
    while (lo < hi) {
        const usize mid = (lo + hi) / 2;
        if (name_of(order[mid]) < name) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < N && name_of(order[lo]) == name ? order[lo] : kNoId;
}
}  // namespace

u32 find_block(std::string_view name) {
    return find_by_name(cmd::kBlocksByName, name, [](u32 i) { return gen::kBlockNames[i]; });
}
u32 find_item(std::string_view name) {
    return find_by_name(cmd::kItemsByName, name, [](u32 i) { return cmd::kItems[i].name; });
}
u32 find_entity_type(std::string_view name) {
    return find_by_name(cmd::kEntityTypesByName, name, [](u32 i) { return gen::entity_type::kNames[i]; });
}
u32 find_biome(std::string_view name) {
    namespace reg = gen::reg;
    namespace biome = gen::reg::worldgen_biome;
    // (The jar's are its names in order, and nearly every one that is asked for is one of them: an import asks for each of a
    // chunk's.)
    const auto* const end = biome::kNames + biome::kCount;
    const auto* const at = std::lower_bound(biome::kNames, end, name);
    const u32 id =
        at != end && *at == name ? static_cast<u32>(at - biome::kNames) : reg::find(reg::registries[biome::kRegistry], name);
    return biome::has(id) ? id : kNoId;
}
u32 find_block_entity_type(std::string_view name) {
    for (u32 i = 0; i < gen::block_entity_type::kCount; ++i)
        if (gen::block_entity_type::kNames[i] == name) return i;
    return kNoId;
}
std::string_view biome_name(u32 biome) {
    const std::span<const std::string_view> names = gen::reg::worldgen_biome::names();
    return biome < names.size() ? names[biome] : "?";
}
std::string_view block_entity_type_name(u32 type) {
    return type < gen::block_entity_type::kCount ? gen::block_entity_type::kNames[type] : "?";
}
u32 biome_count() { return gen::reg::worldgen_biome::count(); }
std::string_view item_name(u32 item) { return item < std::size(cmd::kItems) ? cmd::kItems[item].name : "?"; }
std::string_view item_text_key(u32 item) { return item < std::size(cmd::kItems) ? cmd::kItems[item].key : "?"; }
u32 item_rarity(u32 item) { return item < std::size(cmd::kItems) ? cmd::kItems[item].rarity : 0; }
std::string_view entity_type_name(u32 type) { return type < gen::entity_type::kCount ? gen::entity_type::kNames[type] : "?"; }
bool summonable(u32 type) { return type < gen::entity_type::kCount && cmd::kSummonable[type]; }
u32 spawn_egg_of(u32 type) { return type < std::size(gen::kSpawnEggOf) ? gen::kSpawnEggOf[type] : 0; }
u32 waxed_block(u32 block) { return block < std::size(gen::kWaxed) ? gen::kWaxed[block] : 0; }
// (Both maps are the others turned about, as in the jar: "NEXT_BY_BLOCK.get().inverse()", "WAXABLES.get().inverse()".)
namespace {
struct CopperBack {
    std::array<u16, std::size(gen::kBlocks)> from{};
    std::array<bool, std::size(gen::kBlocks)> waxed{};
    CopperBack() {
        for (u32 b = 0; b < std::size(gen::kBlocks); ++b) {
            if (const u32 next = gen::kBlocks[b].next_stage)
                from[block_of(static_cast<BlockState>(next))] = gen::kBlocks[b].first_state;
            if (const u32 with_wax = gen::kWaxed[b]) waxed[block_of(static_cast<BlockState>(with_wax))] = true;
        }
    }
};
const CopperBack& copper_back() {
    static const CopperBack back;
    return back;
}
}  // namespace
u32 weathered_from(u32 block) { return block < std::size(gen::kBlocks) ? copper_back().from[block] : 0; }
bool has_wax_on(u32 block) { return block < std::size(gen::kBlocks) && copper_back().waxed[block]; }
u32 weathered(u32 block) {
    if (const u32 age = block_info(block).weather) return age - 1;
    if (!has_wax_on(block)) return 0;
    for (u32 bare = 0; bare < std::size(gen::kBlocks); ++bare)
        if (waxed_block(bare) == block_info(block).first_state) return std::max<u32>(block_info(bare).weather, 1) - 1;
    return 0;
}
u32 transformer_of(u32 item) { return item < std::size(gen::kTransformerOf) ? gen::kTransformerOf[item] : 0; }
bool block_transform(u32 transformer, u32 block, u32 face, bool air_above, BlockTransform& out) {
    if (transformer == 0 || transformer >= std::size(gen::kTransformerFirst)) return false;
    for (u32 t = gen::kTransformerFirst[transformer - 1]; t < gen::kTransformerFirst[transformer]; ++t) {
        const gen::BlockTransform& transform = gen::kTransforms[t];
        if (transform.disallowed_faces >> face & 1) continue;
        // RuleBasedStateProvider.getOptionalState: the first rule that holds - each asks which
        // block it is.
        for (u32 r = transform.first_rule, end = r + transform.rules; r < end; ++r) {
            const gen::TransformRule& rule = gen::kTransformRules[r];
            if (rule.block != block || ((rule.flags & gen::kRuleAirAbove) && !air_above)) continue;
            out = {rule.into,
                   transform.sound,
                   transform.level_event,
                   (transform.flags & gen::kTransformFromNeighbors) != 0,
                   (transform.flags & gen::kTransformCopperChest) != 0,
                   transform.item_damage,
                   (rule.flags & gen::kRuleExact) != 0,
                   transform.loot,
                   (transform.flags & gen::kTransformDropAtFace) != 0,
                   (transform.flags & gen::kTransformKeepsItem) == 0};
            return true;
        }
    }
    return false;
}

u32 block_property_count(u32 block) {
    DCHECK(block < state::kBlockCount);
    return static_cast<u32>(cmd::kBlockPropertyFirst[block + 1] - cmd::kBlockPropertyFirst[block]);
}
BlockProperty block_property(u32 block, u32 index) {
    const cmd::BlockProperty& use = cmd::kBlockProperties[cmd::kBlockPropertyFirst[block] + index];
    const cmd::Property& p = cmd::kProperties[use.property];
    return {p.name, {cmd::kPropertyValues + p.first_value, p.values}, use.stride};
}

u32 property_value(BlockState s, std::string_view name) {
    const u32 block = block_of(s);
    for (u32 i = 0; i < block_property_count(block); ++i)
        if (const BlockProperty p = block_property(block, i); p.name == name)
            return (s - block_info(block).first_state) / p.stride % static_cast<u32>(p.values.size());
    return kNoId;
}

BlockState with_property(BlockState s, std::string_view name, u32 value) {
    const u32 block = block_of(s);
    for (u32 i = 0; i < block_property_count(block); ++i)
        if (const BlockProperty p = block_property(block, i); p.name == name) {
            if (value >= p.values.size()) return s;
            const u32 had = (s - block_info(block).first_state) / p.stride % static_cast<u32>(p.values.size());
            return static_cast<BlockState>(s + (value - had) * p.stride);
        }
    return s;
}

BlockState with_properties_of(BlockState into, BlockState from) {
    const u32 block = block_of(from), of = block_of(into);
    for (u32 i = 0, n = block_property_count(block); i < n; ++i) {
        const BlockProperty p = block_property(block, i);
        const u32 value = (from - block_info(block).first_state) / p.stride % static_cast<u32>(p.values.size());
        for (u32 k = 0, m = block_property_count(of); k < m; ++k)
            if (const BlockProperty q = block_property(of, k); q.name == p.name && std::ranges::equal(q.values, p.values)) {
                const u32 had = (into - block_info(of).first_state) / q.stride % static_cast<u32>(q.values.size());
                into = static_cast<BlockState>(into + (value - had) * q.stride);
            }
    }
    return into;
}

std::span<const Box> outline_boxes(BlockState s) {
    const u32 id = state::outline_of(s) & state::kOutlineMask;
    return {gen::kOutlineBoxes + gen::kOutlineFirst[id], gen::kOutlineBoxes + gen::kOutlineFirst[id + 1]};
}

std::span<const Box> visual_boxes(BlockState s, bool& dynamic) {
    const u32 block = block_of(s);
    const auto* const at = std::lower_bound(std::begin(gen::kVisualShapes), std::end(gen::kVisualShapes), block,
                                            [](const gen::VisualShape& v, u32 b) { return v.block < b; });
    if (at == std::end(gen::kVisualShapes) || at->block != block) return collision_boxes(s, dynamic);
    dynamic = false;
    return at->shape == gen::Visual::kNothing ? std::span<const Box>() : outline_boxes(s);
}

bool outline_offset(BlockState s, i32 x, i32 z, double out[3]) {
    out[0] = out[1] = out[2] = 0.0;
    if (LIKELY(!(state::outline_of(s) & state::kOutlineMoves))) return false;
    const u32 block = block_of(s);
    const gen::ShapeOffset* how = nullptr;
    for (const gen::ShapeOffset& o : gen::kShapeOffsets)
        if (o.block == block) how = &o;
    if (!how) return false;
    // Mth.getSeed(x, 0, z): the first product is an int's, the second a long's.
    u64 seed = static_cast<u64>(static_cast<i64>(static_cast<i32>(static_cast<u32>(x) * 3129871u))) ^
               (static_cast<u64>(static_cast<i64>(z)) * 116129781ull);
    seed = seed * seed * 42317861ull + seed * 11ull;
    const i64 bits = static_cast<i64>(seed) >> 16;
    const auto part = [&](u32 shift) { return static_cast<double>(static_cast<float>(bits >> shift & 15) / 15.0f); };
    const double limit = static_cast<double>(how->max_horizontal);
    out[0] = std::clamp((part(0) - 0.5) * 0.5, -limit, limit);
    out[2] = std::clamp((part(8) - 0.5) * 0.5, -limit, limit);
    if (how->xyz) out[1] = (part(4) - 1.0) * static_cast<double>(how->max_vertical);
    return true;
}

std::span<const Box> interaction_boxes(BlockState s) {
    const u32 id = state::outline_of(s) >> state::kInteractionShift & state::kInteractionMask;
    return {gen::kInteractionBoxes + gen::kInteractionFirst[id], gen::kInteractionBoxes + gen::kInteractionFirst[id + 1]};
}

std::span<const Box> collision_boxes(BlockState s, bool& dynamic) {
    const u32 id = state::collision_of(s);
    dynamic = id == state::kDynamicCollision;
    if (dynamic) return {};
    return {gen::kCollisionBoxes + gen::kCollisionFirst[id], gen::kCollisionBoxes + gen::kCollisionFirst[id + 1]};
}

}  // namespace world
