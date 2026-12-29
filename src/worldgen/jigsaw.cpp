// SPDX-License-Identifier: GPL-3.0-or-later
// Jigsaw structures (JigsawStructure, JigsawPlacement and its Placer, StructureTemplatePool and its
// elements, PoolElementStructurePiece of the 26.3 jar): villages, outposts, trail ruins and their
// like - a piece drawn from a start pool, and from every jigsaw block of a piece that stands one
// drawn from the pool that block names, turned and set against it where there is room.
//
// All of it is decided as the structure starts, from the seed and the chunk: which elements, where,
// how turned. Room is a box less the boxes taken out of it (vanilla's VoxelShape, which for boxes of
// whole blocks is that): the space around the start for what is set beside a piece, a piece's own
// box for what is set inside it. A piece that lies on the ground asks the terrain's column for its
// height. What is left for a chunk's decoration is to place each piece's element where the start
// put it (PoolElementStructurePiece.postProcess).
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

#include "base/log.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/place.hpp"
#include "worldgen/placing.hpp"
#include "worldgen/samples.hpp"
#include "worldgen/template.hpp"
#include "worldgen/template_view.hpp"

#include PROTO_GEN_WORLDGEN_HPP
#include PROTO_GEN_WORLDGEN_JIGSAW_HPP

namespace worldgen {

namespace {

namespace jg = proto::gen::worldgen::jigsaw;
namespace wg = proto::gen::worldgen;
using jg::ElementType;

// Piece::own of a PoolElementStructurePiece: its element (jg::kElements), how it is turned, where it
// lies (position), groundLevelDelta, and its junctions - where they are, in bytes from the start's
// pieces, and how many.
enum : u32 { kElement, kTurned, kPosX, kPosY, kPosZ, kGroundDelta, kJunctions, kJunctionCount };

// A JigsawJunction.
struct Junction {
    i32 x, ground_y, z, delta_y;
    i32 rigid;  // destProjection
};

constexpr i32 kUnset = INT32_MIN;
constexpr u16 kNoPool = 0xFFFF;  // a word that is no pool's, a row there is none of
// So many pieces a start at the most: as many as a Start counts. (Vanilla has no end but a pool's own. Of the packs looked at one
// has starts of twenty thousand.)
constexpr usize kMostPieces = 0xFFFF;
// ...and so much work, in steps of a nanosecond or two: a pool may have thousands of elements none of which ever fits, and each
// is tried four ways against all that stands. (The dearest start of those packs is 92 million steps, 0.18 s with its templates
// there.)
constexpr u64 kMostSteps = 1'000'000'000;
constexpr u64 kStepsATry = 100, kStepsAJigsaw = 12, kStepsAColumn = 20'000;

u32 front(u16 jigsaw_state) { return jg::kFront[jigsaw_state - jg::kJigsawFirst]; }
u32 top(u16 jigsaw_state) { return jg::kTop[jigsaw_state - jg::kJigsawFirst]; }

// StructurePoolElement.getBoundingBox. (Not of the empty element, which has none.)
Box element_box(u32 element, Pos at, u32 rotation) {
    const jg::Element& e = jg::kElements[element];
    switch (e.type) {
        case ElementType::kSingle:
        case ElementType::kLegacySingle: return template_box(e.a, at, rotation, Pos{0, 0, 0}, kMirrorNone);
        case ElementType::kList: {
            // ListPoolElement: around all of its elements that have a box.
            Box box{};
            bool any = false;
            for (u32 i = e.a; i < u32{e.a} + e.children; ++i) {
                if (jg::kElements[jg::kChildren[i]].type == ElementType::kEmpty) continue;
                const Box of = element_box(jg::kChildren[i], at, rotation);
                if (any)
                    box.take_in(of);
                else
                    box = of;
                any = true;
            }
            DCHECK(any);
            return box;
        }
        default: return {at.x, at.y, at.z, at.x, at.y, at.z};  // FeaturePoolElement: its size is nothing
    }
}

// Util.shuffle: from the end, each with one drawn from those before it and itself.
template <class T>
void shuffle(std::vector<T>& list, usize from, StartRandom& random) {
    for (usize i = list.size() - from; i > 1; --i)
        std::swap(list[from + i - 1], list[from + static_cast<usize>(random.next_int(static_cast<i32>(i)))]);
}

// StructurePoolElement.getShuffledJigsawBlocks: an element's jigsaws where it lies, in an order that
// is drawn - and then the ones of a higher selection priority first.
void element_jigsaws(u32 element, Pos at, u32 rotation, StartRandom& random, std::vector<TemplateJigsaw>& out) {
    out.clear();
    const jg::Element* e = &jg::kElements[element];
    while (e->type == ElementType::kList) e = &jg::kElements[jg::kChildren[e->a]];  // (ListPoolElement: its first element's)
    switch (e->type) {
        case ElementType::kSingle:
        case ElementType::kLegacySingle:
            template_jigsaws(e->a, at, rotation, out);
            shuffle(out, 0, random);
            // "blocks.sort(HIGHEST_SELECTION_PRIORITY_FIRST)": by insertion, for they are few and mostly in order (measured: a
            // sort that takes memory made the starts of 256 chunks a tenth dearer) - but one template of a pack has two and a
            // half thousand.
            if (out.size() > 64) {
                std::ranges::stable_sort(out, std::ranges::greater(), &TemplateJigsaw::selection_priority);
                return;
            }
            for (usize i = 1; i < out.size(); ++i) {
                if (out[i - 1].selection_priority >= out[i].selection_priority) continue;
                const TemplateJigsaw one = out[i];
                usize at_place = i;
                for (; at_place > 0 && out[at_place - 1].selection_priority < one.selection_priority; --at_place)
                    out[at_place] = out[at_place - 1];
                out[at_place] = one;
            }
            return;
        case ElementType::kFeature:
            // One that looks down, at the feature's place: what looks up at it from below takes it.
            // (It has no name. What it looks for itself is asked by nobody: the pool it draws from is the empty one.)
            static constexpr TemplateJigsaw::Words kFeatures{{}, "minecraft:empty", true};
            out.push_back({.pos = at, .state = jg::kJigsawDownSouth, .pool = jg::kEmptyName, .words = &kFeatures});
            return;
        default: return;
    }
}

// JigsawBlock.canAttach
bool can_attach(const TemplateJigsaw& source, const TemplateJigsaw& target) {
    if (front(source.state) != world::opposite(front(target.state))) return false;
    if (!source.words->rollable && top(source.state) != top(target.state)) return false;
    return target.name == 0 || (source.target == target.name && source.words->target == target.words->name);
}

// The room there is for pieces: a box, less the boxes of what was set into it. (Shapes.joinIsNotEmpty
// of it and a piece's box a quarter of a block in from its faces: is all of the piece in what is left?)
struct Room {
    Box bounds;
    std::vector<Box> taken;

    bool has(const Box& box) const {
        if (box.x0 < bounds.x0 || box.x1 > bounds.x1 || box.y0 < bounds.y0 || box.y1 > bounds.y1 || box.z0 < bounds.z0 ||
            box.z1 > bounds.z1)
            return false;
        for (const Box& other : taken)
            if (other.intersects(box)) return false;
        return true;
    }
};

struct Made {  // a PoolElementStructurePiece in the making
    u32 element;
    Pos at;
    i32 ground_delta;
    u32 rotation;
    Box box;
    std::vector<Junction> junctions;
};

struct Placer {
    StartContext& ctx;
    StartRandom& random;
    const jg::Structure& structure;
    std::vector<Made> pieces;
    std::vector<Room> rooms;
    struct State {
        u32 piece, room;
        i32 depth;
    };
    // SequencedPriorityIterator: the pieces whose jigsaws are still to be followed - those of the
    // highest placement priority first, and of one priority in the order they were added.
    std::map<i32, std::deque<State>, std::greater<i32>> placing;
    std::vector<TemplateJigsaw> source_jigsaws, target_jigsaws;
    std::vector<u16> targets;

    u64 steps = 0;  // kMostSteps
    bool spent() const { return pieces.size() == kMostPieces || steps > kMostSteps; }

    i32 ground_at(const Pos& at) {
        steps += kStepsAColumn;
        return base_height(ctx, at.x, at.z, proto::gen::worldgen::kWorldSurfaceWg);
    }

    // CornerConstraint.test: whether the box of a piece lies where its element has it. (SamplerContext.EMPTY_UNCACHED.)
    std::optional<Sampler> uncached = std::nullopt;
    bool corners_suit(u32 element, const Box& box) {
        const jg::Element& its = jg::kElements[element];
        if (LIKELY(its.check_count == 0)) return true;
        if (!uncached) uncached.emplace(ctx.world.noises(), false);
        for (u32 i = its.checks; i < its.checks + its.check_count; ++i) {
            const jg::CornerCheck& check = jg::kCornerChecks[i];
            const wg::CornerNode& asked = wg::kCornerNodes[ctx.world.preset().corner_nodes + check.function];
            const Box wide = box.inflated(check.padding);
            u32 suit = 0;
            for (u32 corner = 0; corner < 8; ++corner) {
                const bool top = corner & 4;
                if (check.corners != jg::Corners::kAll && top != (check.corners == jg::Corners::kTop)) continue;
                steps += asked.cost;
                const double density = static_cast<double>(uncached->value(
                    asked.node, corner & 1 ? wide.x1 : wide.x0, top ? wide.y1 : wide.y0, corner & 2 ? wide.z1 : wide.z0));
                suit += density >= check.least && density <= check.most;
            }
            if (suit < check.fewest || suit > check.most_corners) return false;
        }
        return true;
    }

    // PoolAliasLookup: the names that stand for another pool in this start - a word, the pool's row.
    std::vector<std::pair<u16, u16>> aliases;

    // PoolAliasLookup.create: the structure's bindings, resolved by a source made of the seed and the
    // place the structure starts at.
    void resolve_aliases(Pos start) {
        if (structure.alias_count == 0) return;
        LegacyRandom source = LegacyRandom(ctx.world.seed()).fork_positional().at(start.x, start.y, start.z);
        // WeightedList.getRandomOrThrow: the entry a number under the total falls into.
        const auto drawn = [&](const jg::Alias& a) -> const jg::AliasEntry& {
            i32 selection = source.next_int(a.total);
            for (u32 i = a.first; i < u32{a.first} + a.count; ++i) {
                selection -= jg::kAliasEntries[i].weight;
                if (selection < 0) return jg::kAliasEntries[i];
            }
            return jg::kAliasEntries[a.first + a.count - 1u];
        };
        const auto resolve = [&](const auto& self, const jg::Alias& a) -> void {
            switch (a.kind) {
                case jg::AliasKind::kDirect: aliases.emplace_back(a.alias, a.first); break;
                case jg::AliasKind::kRandom: aliases.emplace_back(a.alias, drawn(a).a); break;
                case jg::AliasKind::kRandomGroup: {
                    const jg::AliasEntry& group = drawn(a);
                    for (u32 k = group.a; k < u32{group.a} + group.n; ++k) self(self, jg::kAliasGroups[k]);
                }
            }
        };
        for (u32 i = structure.aliases; i < u32{structure.aliases} + structure.alias_count; ++i)
            resolve(resolve, jg::kAliases[i]);
    }

    const jg::Pool* pool_of(u16 word) const {
        if (word == kNoPool) return nullptr;
        for (const auto& [alias, row] : aliases)
            if (alias == word) return row == kNoPool ? nullptr : &jg::kPools[row];
        const u16 row = jg::kPoolOfName[word];
        return row == kNoPool ? nullptr : &jg::kPools[row];
    }
    // "startPool.unwrapKey().flatMap(key -> pools.getOptional(poolAliasLookup.lookup(key))).orElse(startPool.value())"
    const jg::Pool& start_pool() const {
        const jg::Pool& own = jg::kPools[structure.start_pool];
        for (const auto& [alias, row] : aliases)
            if (tpl_name(alias) == own.name) return row == kNoPool ? own : jg::kPools[row];
        return own;
    }
    static std::string_view tpl_name(u16 word) { return proto::gen::worldgen::tpl::kNames[word]; }

    // StructureTemplatePool.getMaxSize: the tallest of its elements but the empty one. The tables know it of the jar's; where
    // packs have templates it is worked out once, when it is first asked for.
    static i32 max_size(const jg::Pool& pool) {
        if (LIKELY(!pack_templates)) return pool.max_size;
        std::atomic<i32>& known = pack_templates->pool_size(static_cast<u32>(&pool - jg::kPools.data()));
        i32 most = known.load(std::memory_order_relaxed);
        if (LIKELY(most != PackTemplates::kUnknown)) return most;
        most = 0;
        u32 last = ~0u;  // (as often as it weighs, one behind the other)
        for (u32 i = pool.first; i < pool.first + pool.count; ++i) {
            const u32 element = jg::kPoolElements[i];
            if (element == std::exchange(last, element) || jg::kElements[element].type == ElementType::kEmpty) continue;
            const Box box = element_box(element, Pos{0, 0, 0}, kRotationNone);
            most = std::max(most, box.y1 - box.y0 + 1);
        }
        known.store(most, std::memory_order_relaxed);
        return most;
    }
    static bool usable(const jg::Pool* pool) { return pool && (pool->count != 0 || pool == &jg::kPools[jg::kEmptyPool]); }

    // StructureTemplatePool.getShuffledTemplates, added to `targets`.
    void shuffled_templates(const jg::Pool& pool) {
        const usize from = targets.size();
        targets.insert(targets.end(), &jg::kPoolElements[pool.first], &jg::kPoolElements[pool.first] + pool.count);
        shuffle(targets, from, random);
    }

    // JigsawPlacement.Placer.tryPlacingChildren: for every jigsaw of the piece, the first element of
    // its pool - then of the pool's fallback - that, turned some way, has a jigsaw to match and room.
    void try_placing_children(u32 source_index, u32 context_room, i32 depth) {
        if (UNLIKELY(spent())) return;
        const u32 source_element = pieces[source_index].element;
        const Pos source_at = pieces[source_index].at;
        const u32 source_rotation = pieces[source_index].rotation;
        const bool source_rigid = jg::kElements[source_element].rigid;
        const Box source_box = pieces[source_index].box;
        const i32 source_ground_delta = pieces[source_index].ground_delta;
        u32 source_room = ~0u;
        element_jigsaws(source_element, source_at, source_rotation, random, source_jigsaws);
        const std::vector<TemplateJigsaw> jigsaws =
            source_jigsaws;  // (the list is the thread's: what is placed below fills it anew)
        for (const TemplateJigsaw& sj : jigsaws) {
            if (UNLIKELY(spent())) return;
            const u32 direction = front(sj.state);
            const Pos target_jigsaw_at{sj.pos.x + world::kStepX[direction], sj.pos.y + world::kStepY[direction],
                                       sj.pos.z + world::kStepZ[direction]};
            const i32 source_local_y = sj.pos.y - source_box.y0;
            i32 base_height_here = kUnset;
            const jg::Pool* const pool = pool_of(sj.pool);
            if (!usable(pool)) continue;
            const jg::Pool* const fallback = pool->fallback == kNoPool ? nullptr : &jg::kPools[pool->fallback];
            if (!usable(fallback)) continue;
            u32 room = context_room;
            if (source_box.contains(target_jigsaw_at.x, target_jigsaw_at.y, target_jigsaw_at.z)) {
                if (source_room == ~0u) {
                    source_room = static_cast<u32>(rooms.size());
                    rooms.push_back({source_box, {}});
                }
                room = source_room;
            }
            targets.clear();
            if (depth != structure.max_depth) shuffled_templates(*pool);
            shuffled_templates(*fallback);
            steps += targets.size() * 4;
            const std::vector<u16> elements = targets;
            bool placed = false;
            for (usize ti = 0; ti < elements.size() && !placed; ++ti) {
                const u32 target_element = elements[ti];
                if (jg::kElements[target_element].type == ElementType::kEmpty) break;
                if (UNLIKELY(spent())) return;
                const bool target_rigid = jg::kElements[target_element].rigid;
                // Rotation.getShuffled
                std::vector<u32> rotations{kRotationNone, kClockwise90, kClockwise180, kCounterclockwise90};
                shuffle(rotations, 0, random);
                for (usize ri = 0; ri < 4 && !placed; ++ri) {
                    const u32 target_rotation = rotations[ri];
                    element_jigsaws(target_element, Pos{0, 0, 0}, target_rotation, random, target_jigsaws);
                    steps += kStepsATry + target_jigsaws.size() * kStepsAJigsaw;
                    const Box hack_box = element_box(target_element, Pos{0, 0, 0}, target_rotation);
                    // The "expansion hack": a low piece is taken for as tall as the tallest piece that could be set into it.
                    i32 expand_to = 0;
                    if (structure.expansion_hack && hack_box.y1 - hack_box.y0 + 1 <= 16) {
                        for (const TemplateJigsaw& tj : target_jigsaws) {
                            const u32 d = front(tj.state);
                            if (!hack_box.contains(tj.pos.x + world::kStepX[d], tj.pos.y + world::kStepY[d],
                                                   tj.pos.z + world::kStepZ[d]))
                                continue;
                            const jg::Pool* const child = pool_of(tj.pool);
                            if (!child) continue;
                            const i32 fallback_size = child->fallback == kNoPool ? 0 : max_size(jg::kPools[child->fallback]);
                            expand_to = std::max(expand_to, std::max(max_size(*child), fallback_size));
                        }
                    }
                    for (const TemplateJigsaw& tj : target_jigsaws) {
                        if (!can_attach(sj, tj)) continue;
                        const Pos raw_at{target_jigsaw_at.x - tj.pos.x, target_jigsaw_at.y - tj.pos.y,
                                         target_jigsaw_at.z - tj.pos.z};
                        const Box raw_box = element_box(target_element, raw_at, target_rotation);
                        const i32 target_local_y = tj.pos.y;
                        const i32 delta_y = source_local_y - target_local_y + world::kStepY[direction];
                        i32 target_box_y;
                        if (source_rigid && target_rigid) {
                            target_box_y = source_box.y0 + delta_y;
                        } else {
                            if (base_height_here == kUnset) base_height_here = ground_at(sj.pos);
                            target_box_y = base_height_here - target_local_y;
                        }
                        const i32 y_offset = target_box_y - raw_box.y0;
                        Box target_box = raw_box;
                        target_box.y0 += y_offset, target_box.y1 += y_offset;
                        const Pos target_at{raw_at.x, raw_at.y + y_offset, raw_at.z};
                        if (expand_to > 0) {
                            const i32 new_size = std::max(expand_to + 1, target_box.y1 - target_box.y0);
                            target_box.y1 = std::max(target_box.y1, target_box.y0 + new_size);
                        }
                        steps += rooms[room].taken.size();
                        if (!rooms[room].has(target_box) || !corners_suit(target_element, target_box)) continue;
                        rooms[room].taken.push_back(target_box);
                        const i32 target_ground_delta =
                            target_rigid ? source_ground_delta - delta_y : 1;  // (getGroundLevelDelta)
                        i32 junction_y;
                        if (source_rigid) {
                            junction_y = source_box.y0 + source_local_y;
                        } else if (target_rigid) {
                            junction_y = target_box_y + target_local_y;
                        } else {
                            if (base_height_here == kUnset) base_height_here = ground_at(sj.pos);
                            junction_y = base_height_here + delta_y / 2;
                        }
                        pieces[source_index].junctions.push_back({target_jigsaw_at.x,
                                                                  junction_y - source_local_y + source_ground_delta,
                                                                  target_jigsaw_at.z, delta_y, target_rigid});
                        Made target{target_element, target_at, target_ground_delta, target_rotation, target_box, {}};
                        target.junctions.push_back(
                            {sj.pos.x, junction_y - target_local_y + target_ground_delta, sj.pos.z, -delta_y, source_rigid});
                        pieces.push_back(std::move(target));
                        if (depth + 1 <= structure.max_depth)
                            placing[sj.placement_priority].push_back({static_cast<u32>(pieces.size() - 1), room, depth + 1});
                        placed = true;
                        break;
                    }
                }
            }
        }
    }
};

// JigsawPlacement.addPieces, from the place `start` on: the pieces, into `placer`. False: the structure has no place there - and
// where ctx asks for no more than that (point_only), that is all that is found out.
// `start_name`: startJigsawName; null: it is not said.
bool add_pieces(StartContext& ctx, StartRandom& random, const jg::Structure& j, const std::string_view* start_name,
                base::BitView biomes, Pos start, Placer& placer) {
    placer.resolve_aliases(start);                              // (JigsawStructure.findGenerationPoint: ahead of it all)
    const u32 rotation = static_cast<u32>(random.next_int(4));  // Rotation.getRandom
    const jg::Pool& pool = placer.start_pool();
    if (pool.count == 0) return false;
    const u32 element =
        jg::kPoolElements[pool.first + static_cast<u32>(random.next_int(static_cast<i32>(pool.count)))];  // getRandomTemplate
    if (jg::kElements[element].type == ElementType::kEmpty) return false;
    // (getRandomNamedJigsaw: the start is set so that its jigsaw of that name comes to lie at the place asked for.)
    Pos anchored = start;
    if (start_name) {
        element_jigsaws(element, start, rotation, random, placer.source_jigsaws);
        bool found = false;
        for (const TemplateJigsaw& jigsaw : placer.source_jigsaws)
            if (jigsaw.name != 0 && jigsaw.words->name == *start_name) {  // "targetJigsawId.equals(jigsaw.name())"
                anchored = jigsaw.pos;
                found = true;
                break;
            }
        if (!found) return false;
    }
    const Pos local{anchored.x - start.x, anchored.y - start.y, anchored.z - start.z};
    const Pos adjusted{start.x - local.x, start.y - local.y, start.z - local.z};
    Made center{element, adjusted, 1, rotation, element_box(element, adjusted, rotation), {}};
    const i32 center_x = (center.box.x1 + center.box.x0) / 2, center_z = (center.box.z1 + center.box.z0) / 2;
    i32 bottom_y = adjusted.y;
    if (j.heightmap != 0) {
        if (!could_exist_in_column(ctx, biomes, center_x, center_z, ctx.world.level_min_y(),
                                   ctx.world.level_min_y() + ctx.world.level_height() - 1))
            return false;
        bottom_y = start.y + base_height(ctx, center_x, center_z, j.heightmap);
    }
    const i32 up = bottom_y - (center.box.y0 + center.ground_delta);
    center.box.y0 += up, center.box.y1 += up;
    center.at.y += up;
    // isStartTooCloseToWorldHeightLimits
    const i32 world_bottom = ctx.world.level_min_y(), world_top = world_bottom + ctx.world.level_height() - 1;
    if ((j.pad_bottom | j.pad_top) != 0 && (center.box.y0 < world_bottom + j.pad_bottom || center.box.y1 > world_top - j.pad_top))
        return false;
    const i32 center_y = bottom_y + local.y;
    if (!valid_biome(ctx, biomes, center_x, center_y, center_z) || !placer.corners_suit(element, center.box)) return false;
    if (ctx.point_only) return true;

    // The pieces: the start, and - if anything may be set against it - whatever its jigsaws lead to,
    // no further from its middle than the structure allows.
    const Box center_box = center.box;
    placer.pieces.push_back(std::move(center));
    if (j.max_depth > 0) {
        Room around{{center_x - j.max_horizontal, std::max(center_y - j.max_vertical, world_bottom + j.pad_bottom),
                     center_z - j.max_horizontal, center_x + j.max_horizontal,
                     std::min(center_y + j.max_vertical + 1, world_top + 1 - j.pad_top) - 1, center_z + j.max_horizontal},
                    {center_box}};
        placer.rooms.push_back(std::move(around));
        placer.try_placing_children(0, 0, 0);
        while (!placer.placing.empty()) {
            auto first = placer.placing.begin();
            const Placer::State state = first->second.front();
            first->second.pop_front();
            if (first->second.empty()) placer.placing.erase(first);
            placer.try_placing_children(state.piece, state.room, state.depth);
        }
    }
    return true;
}

}  // namespace

// JigsawStructure.findGenerationPoint.
bool start_jigsaw(StartContext& ctx, u32 structure, StartRandom& random) {
    const st::Structure& s = st::kStructures[structure];
    const jg::Structure& j = jg::kStructures[s.param];
    // "pieces.add(centerPiece); if (maxDepth > 0) { ... pieces.forEach(builder::addPiece); }": of a size of nought not even the
    // first is built, and a start without a piece is none (StructurePiecesBuilder.build: null).
    if (j.max_depth <= 0) return false;
    // (HeightProvider.sample: a number, or one drawn between two - UniformHeight.)
    const i32 height = UNLIKELY(j.height != 0)       ? drawn(ft::kHeights[j.height - 1u], random, counted_from(ctx))
                       : j.start_low == j.start_high ? j.start_low
                                                     : random.next_int(j.start_high - j.start_low + 1) + j.start_low;
    Placer placer{ctx, random, j, {}, {}, {}, {}, {}, {}, 0, {}, {}};
    const bool named = j.start_jigsaw != 0xFFFF;
    const std::string_view start_name = named ? Placer::tpl_name(j.start_jigsaw) : std::string_view();
    if (!add_pieces(ctx, random, j, named ? &start_name : nullptr, ctx.placements.biomes(structure),
                    {ctx.cx * 16, height, ctx.cz * 16}, placer))
        return false;
    if (ctx.point_only) return true;
    if (static std::atomic<bool> said; UNLIKELY(placer.spent()) && !said.exchange(true))
        LOG_WARN(
            "The structure %.*s in the chunk %d, %d comes to more than there is of one, and ends after %zu pieces (this is said "
            "once)",
            static_cast<int>(s.name.size()), s.name.data(), ctx.cx, ctx.cz, placer.pieces.size());

    std::vector<Piece> pieces(placer.pieces.size());
    std::vector<Junction> junctions;
    Box around = placer.pieces[0].box;
    for (usize i = 0; i < pieces.size(); ++i) {
        const Made& made = placer.pieces[i];
        Piece& p = pieces[i];
        p = Piece{};
        p.box = made.box;
        p.type = static_cast<u8>(PieceType::kJigsaw);
        p.orientation = kNoDirection;
        p.own[kElement] = static_cast<i32>(made.element);
        p.own[kTurned] = static_cast<i32>(made.rotation);
        p.own[kPosX] = made.at.x, p.own[kPosY] = made.at.y, p.own[kPosZ] = made.at.z;
        p.own[kGroundDelta] = made.ground_delta;
        p.own[kJunctions] = static_cast<i32>(pieces.size() * sizeof(Piece) + junctions.size() * sizeof(Junction));
        p.own[kJunctionCount] = static_cast<i32>(made.junctions.size());
        junctions.insert(junctions.end(), made.junctions.begin(), made.junctions.end());
        around.take_in(made.box);
    }
    std::vector<u8> held(pieces.size() * sizeof(Piece) + junctions.size() * sizeof(Junction));
    std::memcpy(held.data(), pieces.data(), pieces.size() * sizeof(Piece));
    if (!junctions.empty())
        std::memcpy(held.data() + pieces.size() * sizeof(Piece), junctions.data(), junctions.size() * sizeof(Junction));
    if (s.adaptation != st::Adaptation::kNone) around = around.inflated(12);
    ctx.out.add(ctx.cx, ctx.cz, structure, static_cast<u32>(pieces.size()), around, held.data(), held.size());
    return true;
}

// ---------------------------------------------------------------------------- placing

namespace {

// StructurePoolElement.place. False: nothing of it was placed (which ends a list of elements).
bool place_element(Placing& p, u32 element, Pos at, u32 rotation, bool waterlog, Pos reference, bool keep_jigsaws = false) {
    const jg::Element& e = jg::kElements[element];
    switch (e.type) {
        case ElementType::kEmpty: return true;
        case ElementType::kFeature: {
            // FeaturePoolElement: the placed feature, at the element's place.
            if (p.once && (at.x >> 4 != p.region.center_x() || at.z >> 4 != p.region.center_z())) return true;
            Decorator decorator(p.region, p.work);
            const Region::Share share(p.region, Region::kFeatureWork);
            return decorator.place(e.a, p.random, at, nullptr);
        }
        case ElementType::kList:
            for (u32 i = e.a; i < u32{e.a} + e.children; ++i)
                if (!place_element(p, jg::kChildren[i], at, rotation, waterlog, reference, keep_jigsaws)) return false;
            return true;
        default: break;
    }
    // SinglePoolElement.getSettings: the part of the template that lies in the chunk, its blocks as they
    // are to stand, its jigsaws what they name; then the element's own processors, and - of one that
    // lies on the ground - each block at the height of its column. A legacy element leaves its air out.
    TemplateSettings s;
    s.rotation = rotation;
    s.boxed = true;
    s.box = p.chunk;
    s.known_shape = true;
    s.finalize_entities = true;
    s.reference = reference;
    s.waterlog = e.liquid == 0 ? waterlog : e.liquid == 1;
    const bool legacy = e.type == ElementType::kLegacySingle;
    if (!legacy) s.add(ft::piece::kIgnoreStructureBlock);
    if (!keep_jigsaws) s.add(ft::Processor{ft::ProcessorOp::kJigsawReplacement, 0.0f, 0, 0, 0});
    s.add(ft::ProcessorList{e.processors, e.processor_count});
    if (!e.rigid) s.add(ft::Processor{ft::ProcessorOp::kGravity, 0.0f, world::heightmap::kWorldSurfaceWg, 0, 0, -1});
    if (legacy) s.add(ft::piece::kIgnoreStructureAndAir);
    // (The element's markers go through the processors once more and are handed to handleDataMarker,
    // which does nothing: no source of numbers they share is drawn from, and nothing is set.)
    return TemplatePlacer(p.region, p.work).place(e.a, at, s, p.random, 18);
}

}  // namespace

void place_jigsaw(Placing& p, const Piece& piece, const References::Of& of) {
    const jg::Structure& j = jg::kStructures[st::kStructures[of.start->structure].param];
    // StructureStart.placeInChunk: the place the pieces are told of - the middle of the first piece, at its foot.
    const Box& first = pieces_of(*of.start, of.base)[0].box;
    const Pos reference{first.x0 + (first.x1 - first.x0 + 1) / 2, first.y0, first.z0 + (first.z1 - first.z0 + 1) / 2};
    place_element(p, static_cast<u32>(piece.own[kElement]), {piece.own[kPosX], piece.own[kPosY], piece.own[kPosZ]},
                  static_cast<u32>(piece.own[kTurned]), j.waterlog, reference);
}

// ---------------------------------------------------------------------------- `/place jigsaw` (worldgen/place.hpp)

u32 pool_count() { return std::size(jg::kPools); }
std::string_view pool_name(u32 pool) { return jg::kPools[pool].name; }

// JigsawPlacement.generateJigsaw, up to its pieces.
bool jigsaw_parts(const PlaceWorld& in, u32 pool, std::string_view target, i32 max_depth, Pos at, std::vector<JigsawPart>& out) {
    out.clear();
    Sampler climate_sampler(in.world.noises()), column(in.world.noises());
    StartClimate climate{climate_sampler, in.world.generation()};
    if (in.ground) climate.only = in.biome;
    const StructurePlacements none(in.world, 0);
    StartsBuilder unused;
    StartContext ctx{in.world, none, climate, column, at.x >> 4, at.z >> 4, unused, false, true, in.ground};
    // "maxDepth, position, false, Optional.empty(), new MaxDistance(128), PoolAliasLookup.EMPTY, DEFAULT_DIMENSION_PADDING,
    // DEFAULT_LIQUID_SETTINGS": no expansion, no heightmap, no padding, and water stays in what is put into it.
    jg::Structure ask{};
    ask.start_pool = static_cast<u16>(pool);
    ask.max_depth = max_depth;
    ask.max_horizontal = ask.max_vertical = 128;
    ask.waterlog = true;
    StartRandom random{LegacyRandom(0)};
    random.set_large_feature_seed(in.world.seed(), ctx.cx, ctx.cz);  // Structure.GenerationContext.makeRandom
    Placer placer{ctx, random, ask, {}, {}, {}, {}, {}, {}, 0, {}, {}};
    if (!add_pieces(ctx, random, ask, &target, {}, at, placer)) return false;  // "Optional.of(target)"
    if (max_depth <= 0) return true;  // "pieces.add(centerPiece); if (maxDepth > 0) { ... }": not even the first is built
    for (const Made& made : placer.pieces) out.push_back({made.element, made.at, made.rotation, made.box});
    return true;
}

void place_jigsaw_part(Region& region, FeatureWork& work, FeatureRandom& random, const JigsawPart& part, Pos reference,
                       bool keep_jigsaws) {
    Piece piece{};
    piece.box = part.box;
    piece.orientation = kNoDirection;
    Placing p(region, work, random, piece);
    p.once = true;
    place_element(p, part.element, part.at, part.rotation, true, reference, keep_jigsaws);
}

void write_jigsaw(nbt::Writer& w, const Start& start, const Piece& piece, const u8* base) {
    static constexpr std::string_view kRotations[4] = {"NONE", "CLOCKWISE_90", "CLOCKWISE_180", "COUNTERCLOCKWISE_90"};
    const jg::Structure& j = jg::kStructures[st::kStructures[start.structure].param];
    const jg::Element& e = jg::kElements[piece.own[kElement]];
    w.put_int("PosX", piece.own[kPosX]);
    w.put_int("PosY", piece.own[kPosY]);
    w.put_int("PosZ", piece.own[kPosZ]);
    w.put_int("ground_level_delta", piece.own[kGroundDelta]);
    w.begin_compound("pool_element");
    if (e.tag_len != 0) {
        w.put_raw({&jg::kTagBytes[e.tag], e.tag_len});
    } else {  // (of a pack's no more than which it is: nobody reads this but who compares it - structure_probe.py)
        static constexpr std::string_view kTypes[] = {"minecraft:empty_pool_element", "minecraft:single_pool_element",
                                                      "minecraft:legacy_single_pool_element", "minecraft:feature_pool_element",
                                                      "minecraft:list_pool_element"};
        if (e.type == ElementType::kSingle || e.type == ElementType::kLegacySingle) w.put_string("location", template_name(e.a));
        w.put_string("element_type", kTypes[static_cast<u32>(e.type)]);
    }
    w.end_compound();
    w.put_string("rotation", kRotations[piece.own[kTurned]]);
    const u32 count = static_cast<u32>(piece.own[kJunctionCount]);
    w.begin_list("junctions", count ? nbt::kCompound : nbt::kEnd, count);
    for (u32 i = 0; i < count; ++i) {
        Junction junction;
        std::memcpy(&junction, base + start.data + piece.own[kJunctions] + usize{i} * sizeof(Junction), sizeof junction);
        w.begin_compound();
        w.put_int("source_x", junction.x);
        w.put_int("source_ground_y", junction.ground_y);
        w.put_int("source_z", junction.z);
        w.put_int("delta_y", junction.delta_y);
        w.put_string("dest_proj", junction.rigid ? "rigid" : "terrain_matching");
        w.end_compound();
    }
    if (!j.waterlog) w.put_string("liquid_settings", "ignore_waterlogging");
}

// Beardifier.forStructuresInChunk: of the starts a chunk refers to whose structure the terrain gives
// way to, every piece within twelve blocks of the chunk - a jigsaw's piece if it stands rigid, with
// the joints it has there; any other piece as it is.
void collect_beard(const References& starts, i32 cx, i32 cz, Beard& out) {
    out.clear();
    const i32 min_x = cx * 16, min_z = cz * 16;
    for (const References::Of& of : starts.list) {
        const st::Structure& s = st::kStructures[of.start->structure];
        if (s.adaptation == st::Adaptation::kNone) continue;
        const Beard::Adjustment adjustment = static_cast<Beard::Adjustment>(s.adaptation);
        const Piece* pieces = pieces_of(*of.start, of.base);
        for (u32 i = 0; i < of.start->pieces; ++i) {
            const Piece& piece = pieces[i];
            if (!piece.box.intersects(min_x - 12, min_z - 12, min_x + 15 + 12, min_z + 15 + 12)) continue;  // isCloseToChunk
            if (static_cast<PieceType>(piece.type) != PieceType::kJigsaw) {
                out.add(piece.box, adjustment, 0);
                continue;
            }
            if (jg::kElements[piece.own[kElement]].rigid) out.add(piece.box, adjustment, piece.own[kGroundDelta]);
            for (i32 k = 0; k < piece.own[kJunctionCount]; ++k) {
                Junction junction;
                std::memcpy(&junction,
                            of.base + of.start->data + piece.own[kJunctions] + static_cast<usize>(k) * sizeof(Junction),
                            sizeof junction);
                if (junction.x > min_x - 12 && junction.z > min_z - 12 && junction.x < min_x + 15 + 12 &&
                    junction.z < min_z + 15 + 12)
                    out.add_junction(junction.x, junction.ground_y, junction.z);
            }
        }
    }
}

}  // namespace worldgen
