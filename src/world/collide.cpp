// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/collide.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <type_traits>

#include "world/block.hpp"
#include "world/fluid.hpp"
#include "world/rail.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace world {

const double* moved_collision_box(BlockState s) {
    namespace physics = proto::gen::physics;
    const unsigned short* const at = std::lower_bound(std::begin(physics::kMovedStates), std::end(physics::kMovedStates), s);
    if (at == std::end(physics::kMovedStates) || *at != s) return nullptr;
    return physics::kMovedBoxes[physics::kMovedBoxOf[at - physics::kMovedStates]];
}

std::span<const Box> collision_boxes_at(BlockState s, i32 x, i32 z, Box& own) {
    bool dynamic = false;
    const std::span<const Box> boxes = collision_boxes(s, dynamic);
    if (LIKELY(!dynamic)) return boxes;
    const double* const b = moved_collision_box(s);  // x0 x1 y0 y1 z0 z1
    if (!b) return {};
    double off[3];
    outline_offset(s, x, z, off);
    own = {{b[0] + off[0], b[2] + off[1], b[4] + off[2]}, {b[1] + off[0], b[3] + off[1], b[5] + off[2]}};
    return {&own, 1};
}

namespace {

namespace physics = proto::gen::physics;

constexpr double kEps = 1.0e-7;  // Shapes.EPSILON

ALWAYS_INLINE i32 floor_i(double v) {  // Mth.floor
    const i32 i = static_cast<i32>(v);
    return v < static_cast<double>(i) ? i - 1 : i;
}

// The block states of a small part of the world, read through the chunk that was asked last:
// a query's cells lie in one chunk, rarely in two or four.
class Cells {
  public:
    explicit Cells(const Dimension& w) : w_(w), min_y_(w.min_y()), sections_(w.sections()) {}
    ALWAYS_INLINE BlockState at(i32 x, i32 y, i32 z) {
        const i32 cx = x >> 4, cz = z >> 4;
        if (UNLIKELY(cx != cx_ || cz != cz_)) {
            cx_ = cx, cz_ = cz;
            chunk_ = w_.find(cx, cz);
        }
        const u32 si = static_cast<u32>((y - min_y_) >> 4);
        if (UNLIKELY(!chunk_ || si >= sections_)) return kAir;  // BlockCollisions skips what is not loaded
        return chunk_->sections[si].get(
            Section::index(static_cast<u32>(x & 15), static_cast<u32>(y & 15), static_cast<u32>(z & 15)));
    }

  private:
    const Dimension& w_;
    const Chunk* chunk_ = nullptr;
    i32 cx_ = INT32_MIN, cz_ = INT32_MIN;
    i32 min_y_;
    u32 sections_;
};

// ---------------------------------------------------------------------------- shapes
//
// A VoxelShape as vanilla's algorithms see one: per axis a list of coordinates, and the cells
// they cut, some of them full.
struct Voxels {
    const double* coords[3];          // n[a] + 1 of them
    double offset[3];                 // VoxelShape.move: an OffsetDoubleList adds it to every coordinate
    u32 n[3];                         // cells along each axis
    const unsigned long long* cells;  // bit (x * n[1] + y) * n[2] + z

    ALWAYS_INLINE double at(u32 axis, u32 i) const { return coords[axis][i] + offset[axis]; }
    // DiscreteVoxelShape.isFullWide: a cell outside the grid is empty.
    ALWAYS_INLINE bool full(i32 x, i32 y, i32 z) const {
        if (x < 0 || y < 0 || z < 0 || static_cast<u32>(x) >= n[0] || static_cast<u32>(y) >= n[1] || static_cast<u32>(z) >= n[2])
            return false;
        const u32 bit = (static_cast<u32>(x) * n[1] + static_cast<u32>(y)) * n[2] + static_cast<u32>(z);
        return (cells[bit >> 6] >> (bit & 63)) & 1;
    }
};

// A block's collision shape, moved to the block.
ALWAYS_INLINE Voxels voxels_of(u32 shape, i32 x, i32 y, i32 z) {
    const physics::Shape& s = physics::kShapes[shape];
    const double* c = physics::kShapeCoords + s.coords;
    return {{c, c + s.nx + 1, c + s.nx + s.ny + 2},
            {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)},
            {s.nx, s.ny, s.nz},
            physics::kShapeCells + s.cells};
}

// VoxelShape.findIndex: the cell `v` is in along an axis - -1 in front of the first, n behind the last.
ALWAYS_INLINE i32 find_index(const Voxels& s, u32 axis, double v) {
    const u32 n = s.n[axis];
    u32 i = 0;
    while (i <= n && !(v < s.at(axis, i))) ++i;  // Mth.binarySearch(0, n + 1, i -> v < get(i)): the lists ascend
    return static_cast<i32>(i) - 1;
}

// VoxelShape.min / max: where its full cells begin and end.
double shape_min(const Voxels& s, u32 axis) {
    const u32 b = (axis + 1) % 3, c = (axis + 2) % 3;
    i32 idx[3];
    for (u32 i = 0; i < s.n[axis]; ++i)
        for (u32 j = 0; j < s.n[b]; ++j)
            for (u32 k = 0; k < s.n[c]; ++k) {
                idx[axis] = static_cast<i32>(i), idx[b] = static_cast<i32>(j), idx[c] = static_cast<i32>(k);
                if (s.full(idx[0], idx[1], idx[2])) return s.at(axis, i);
            }
    return std::numeric_limits<double>::infinity();
}
double shape_max(const Voxels& s, u32 axis) {
    const u32 b = (axis + 1) % 3, c = (axis + 2) % 3;
    i32 idx[3];
    for (u32 i = s.n[axis]; i-- > 0;)
        for (u32 j = 0; j < s.n[b]; ++j)
            for (u32 k = 0; k < s.n[c]; ++k) {
                idx[axis] = static_cast<i32>(i), idx[b] = static_cast<i32>(j), idx[c] = static_cast<i32>(k);
                if (s.full(idx[0], idx[1], idx[2])) return s.at(axis, i + 1);
            }
    return -std::numeric_limits<double>::infinity();
}

// Shapes.create(box): the shape BlockCollisions makes of the box it asks about. A box whose
// corners all lie on eighths inside the unit cube becomes a grid of up to 8 cells an axis (and
// loses up to 1e-7 of its corners to the grid); any other box is one cell of its own size.
struct BoxShape {
    Voxels v;
    double coords[3][9];
    unsigned long long cells[8];
    bool made = false;
    bool empty = false;  // thinner than 1e-7 somewhere: Shapes.empty()
    bool plain = false;  // one cell, with the box's own coordinates (an ArrayVoxelShape)
};

i32 find_bits(double lo, double hi) {  // Shapes.findBits
    if (lo < -kEps || hi > 1.0000001) return -1;
    for (i32 bits = 0; bits <= 3; ++bits) {
        const i32 intervals = 1 << bits;
        const double a = lo * static_cast<double>(intervals), b = hi * static_cast<double>(intervals);
        // Math.round: the nearest whole number, halves upwards.
        if (std::fabs(a - std::floor(a + 0.5)) < kEps * static_cast<double>(intervals) &&
            std::fabs(b - std::floor(b + 0.5)) < kEps * static_cast<double>(intervals))
            return bits;
    }
    return -1;
}

NOINLINE void make_box_shape(const Aabb& box, BoxShape& s) {
    s.made = true;
    s.empty = box.max[0] - box.min[0] < kEps || box.max[1] - box.min[1] < kEps || box.max[2] - box.min[2] < kEps;
    if (s.empty) return;
    const i32 bits[3] = {find_bits(box.min[0], box.max[0]), find_bits(box.min[1], box.max[1]), find_bits(box.min[2], box.max[2])};
    s.v.cells = s.cells;
    for (u32 a = 0; a < 3; ++a) {
        s.v.coords[a] = s.coords[a];
        s.v.offset[a] = 0.0;
    }
    if (bits[0] < 0 || bits[1] < 0 || bits[2] < 0) {
        for (u32 a = 0; a < 3; ++a) {
            s.coords[a][0] = box.min[a];
            s.coords[a][1] = box.max[a];
            s.v.n[a] = 1;
        }
        s.cells[0] = 1;
        s.plain = true;
        return;
    }
    // A CubeVoxelShape (Shapes.block() itself when every axis has one cell): coordinate i of an
    // axis with `size` cells is i / size (CubePointRange), the cells between the rounded corners are full.
    i32 first[3], last[3];
    for (u32 a = 0; a < 3; ++a) {
        const i32 size = 1 << bits[a];
        s.v.n[a] = static_cast<u32>(size);
        for (i32 i = 0; i <= size; ++i) s.coords[a][i] = static_cast<double>(i) / static_cast<double>(size);
        first[a] = static_cast<i32>(std::floor(box.min[a] * static_cast<double>(size) + 0.5));
        last[a] = static_cast<i32>(std::floor(box.max[a] * static_cast<double>(size) + 0.5));
    }
    std::fill(std::begin(s.cells), std::end(s.cells), 0);
    for (i32 x = first[0]; x < last[0]; ++x)
        for (i32 y = first[1]; y < last[1]; ++y)
            for (i32 z = first[2]; z < last[2]; ++z) {
                const u32 bit = (static_cast<u32>(x) * s.v.n[1] + static_cast<u32>(y)) * s.v.n[2] + static_cast<u32>(z);
                s.cells[bit >> 6] |= 1ull << (bit & 63);
            }
}

// The cells two coordinate lists cut one axis into, each with the cell of either shape it lies in.
struct Merged {
    i32 first[64], second[64];
    u32 n = 0;
};

// Shapes.createIndexMerger(cost, first.getCoords(axis), second.getCoords(axis), false, false),
// run through forMergedIndexes. False when the two do not overlap along this axis at all
// (NonOverlappingMerger: no cell lies in both). `a` is a moved shape: its lists are
// OffsetDoubleLists, so the two are never both CubePointRanges and never a DiscreteCubeMerger.
bool merge_axis(const Voxels& a, const Voxels& b, u32 axis, Merged& out) {
    const u32 na = a.n[axis], nb = b.n[axis];
    out.n = 0;
    if (a.at(axis, na) < b.at(axis, 0) - kEps) return false;
    if (b.at(axis, nb) < a.at(axis, 0) - kEps) return false;
    if (na == nb) {  // IdenticalMerger: the same list
        bool same = true;
        for (u32 i = 0; i <= na && same; ++i) same = a.at(axis, i) == b.at(axis, i);
        if (same) {
            for (u32 i = 0; i < na; ++i) out.first[i] = out.second[i] = static_cast<i32>(i);
            out.n = na;
            return true;
        }
    }
    // IndirectMerger: the two lists merged; coordinates within 1e-7 of each other are one, and
    // (for AND) what comes before the other list has begun, or after it has ended, is left out.
    const u32 size_a = na + 1, size_b = nb + 1;
    DCHECK(size_a + size_b <= 64);
    double last = std::numeric_limits<double>::quiet_NaN();
    u32 ia = 0, ib = 0, r = 0;
    for (;;) {
        const bool out_a = ia >= size_a, out_b = ib >= size_b;
        if (out_a && out_b) break;
        const bool chose_a = !out_a && (out_b || a.at(axis, ia) < b.at(axis, ib) + kEps);
        if (chose_a) {
            ++ia;
            if (ib == 0 || out_b) continue;
        } else {
            ++ib;
            if (ia == 0 || out_a) continue;
        }
        const i32 ca = static_cast<i32>(ia) - 1, cb = static_cast<i32>(ib) - 1;
        const double next = chose_a ? a.at(axis, static_cast<u32>(ca)) : b.at(axis, static_cast<u32>(cb));
        if (!(last >= next - kEps)) {
            out.first[r] = ca;
            out.second[r] = cb;
            ++r;
            last = next;
        } else {
            out.first[r - 1] = ca;
            out.second[r - 1] = cb;
        }
    }
    out.n = r > 1 ? r - 1 : 0;  // forMergedIndexes: the cells between the coordinates
    return true;
}

// Shapes.joinIsNotEmpty(a, b, BooleanOp.AND) for two shapes that are not empty: is some cell in both?
NOINLINE bool join_is_not_empty(const Voxels& a, const Voxels& b) {
    for (u32 axis = 0; axis < 3; ++axis) {
        if (shape_max(a, axis) < shape_min(b, axis) - kEps) return false;
        if (shape_max(b, axis) < shape_min(a, axis) - kEps) return false;
    }
    Merged m[3];
    for (u32 axis = 0; axis < 3; ++axis)
        if (!merge_axis(a, b, axis, m[axis])) return false;
    for (u32 i = 0; i < m[0].n; ++i)
        for (u32 j = 0; j < m[1].n; ++j)
            for (u32 k = 0; k < m[2].n; ++k)
                if (a.full(m[0].first[i], m[1].first[j], m[2].first[k]) && b.full(m[0].second[i], m[1].second[j], m[2].second[k]))
                    return true;
    return false;
}

// The same along one axis for two shapes of one cell each, [a0, a1] and [e0, e1]: do the
// merged lists leave a cell that lies in both? The comparisons are merge_axis's, in its order,
// with what it does for two coordinates a list written out.
ALWAYS_INLINE bool cells_meet(double a0, double a1, double e0, double e1) {
    if (a1 < e0 - kEps) return false;
    if (e1 < a0 - kEps) return false;
    if (a0 == e0 && a1 == e1) return true;
    if (a0 < e0 + kEps) {                  // the block's first coordinate comes first, and is left out
        if (a1 < e0 + kEps) return false;  // ...its second too: it ends where the box begins
        // e0 is the first coordinate kept. Then the nearer of the two ends closes the cell -
        // unless it is within 1e-7 of e0, which makes it the same coordinate.
        return !(e0 >= (a1 < e1 + kEps ? a1 : e1) - kEps);
    }
    if (!(a0 < e1 + kEps)) return false;  // the box ends where the block begins
    return !(a0 >= (a1 < e1 + kEps ? a1 : e1) - kEps);
}

// ---------------------------------------------------------------------------- BlockCollisions
//
// f(collider) for every collision shape `box` meets, in the order vanilla's cursor walks the
// cells: x fastest, then y, then z, over the box grown by 1e-7 and by one more cell on every
// side. Cells on a face of that range only count for shapes that reach out of their block,
// cells on an edge only for a moving piston (whose shape depends on who asks: none here),
// corners not at all. Returns true as soon as f does.
//
// kLiteral: every step as vanilla takes it. Otherwise nothing is read at all when the
// sections around hold only air, the cells on the faces are read only when those sections may
// hold a shape that reaches out (a fence anywhere near makes a query read some 56 cells where
// 8 would do: the "fences" rows of bench "physics" are three to four times the others), and a
// shape of one cell is compared with the box by cells_meet(). (Bench "physics: items falling",
// i5-9300H: 194 ns a tick with every cell read, 138 with the sections asked first.)
template <bool kLiteral, class F>
ALWAYS_INLINE bool block_collisions(const Dimension& w, const Aabb& box, u32 near, Who who, F&& f) {
    const i32 x0 = floor_i(box.min[0] - kEps) - 1, x1 = floor_i(box.max[0] + kEps) + 1;
    const i32 y0 = floor_i(box.min[1] - kEps) - 1, y1 = floor_i(box.max[1] + kEps) + 1;
    const i32 z0 = floor_i(box.min[2] - kEps) - 1, z1 = floor_i(box.max[2] + kEps) + 1;
    i32 skip = 0;
    if (!kLiteral) {
        const u32 holds = near == kAskSections ? w.holds(x0, y0, z0, x1, y1, z1) : near;
        if (!(holds & Dimension::kBlocks)) return false;
        skip = (holds & Dimension::kLarge) ? 0 : 1;
    }
    Cells cells(w);
    BoxShape entity;
    for (i32 z = z0 + skip; z <= z1 - skip; ++z) {
        const u32 tz = (z == z0) | (z == z1);
        for (i32 y = y0 + skip; y <= y1 - skip; ++y) {
            const u32 tyz = tz + ((y == y0) | (y == y1));
            for (i32 x = x0 + skip; x <= x1 - skip; ++x) {
                const u32 type = tyz + ((x == x0) | (x == x1));
                if (type == 3) continue;
                const BlockState s = cells.at(x, y, z);
                if (LIKELY(s == kAir)) continue;
                const u32 p = physics::kState[s];
                u32 kind = p & physics::kShapeMask;
                // A shape of one cell that the block has for who asks alone: x0 x1 y0 y1 z0 z1.
                // FALLING_COLLISION_SHAPE: Shapes.box(0, 0, 0, 1, 0.9f, 1) - off the grid of eighths.
                static constexpr double kSnowFalling[6] = {0.0, 1.0, 0.0, 0.8999999761581421, 0.0, 1.0};
                // ScaffoldingBlock.SHAPE_UNSTABLE_BOTTOM: Block.column(16, 0, 2).
                static constexpr double kScaffoldFloor[6] = {0.0, 1.0, 0.0, 0.125, 0.0, 1.0};
                // Strider.getLiquidCollisionShape: Block.column(16, 0, 8).
                static constexpr double kLavaFloor[6] = {0.0, 1.0, 0.0, 0.5, 0.0, 1.0};
                const double* own_box = nullptr;
                // A shape that is its block entity's (kMovingShape: only such a block is "large" with no shape, or
                // as a whole block): what a piston is moving, wherever on the faces and edges of the range it is
                // ("if (boundaryCount == 2 && !state.is(Blocks.MOVING_PISTON)) continue"), and a shulker box whose
                // lid is not down. Each box of it is a shape of one cell - the grid Shapes.or would leave of a
                // moved block's boxes, or of a head and its base, is not made: the boxes stop what the grid stops.
                static_assert(physics::kShapeNone == 0 && physics::kShapeCube == 1 && physics::kLarge == 4);
                if (UNLIKELY((p & 6) == physics::kLarge) &&  // (large, and no shape or a whole block: one test)
                    (physics::kMaterials[p >> physics::kMaterialShift].flags & physics::kMovingShape)) {
                    if (type == 2 && kind != physics::kShapeNone) continue;
                    double boxes[Dimension::kMovingBoxes][6];
                    const i32 count = w.moving_shape(x, y, z, s, boxes);
                    if (count != Dimension::kTableShape || kind == physics::kShapeNone) {
                        if (count <= 0) continue;
                        if (!entity.made) make_box_shape(box, entity);
                        if (entity.empty) continue;
                        static constexpr unsigned long long kOneCell = 1;
                        for (i32 i = 0; i < count; ++i) {
                            const double* b = boxes[i];
                            const double coords[6] = {b[0], b[3], b[1], b[4], b[2], b[5]};
                            const Voxels own{{coords, coords + 2, coords + 4}, {0.0, 0.0, 0.0}, {1, 1, 1}, &kOneCell};
                            if (!join_is_not_empty(own, entity.v)) continue;
                            Collider c;
                            c.x = x, c.y = y, c.z = z;
                            c.box = {{b[0], b[1], b[2]}, {b[3], b[4], b[5]}};
                            c.shape = 0;
                            if (f(c)) return true;
                        }
                        continue;
                    }
                    if (type == 2) continue;
                }
                if (kind == physics::kShapeNone) {
                    if (UNLIKELY(who.lava) && s == static_cast<BlockState>(proto::gen::block::kLava)) {
                        // Lava, to a strider (LiquidBlock.getCollisionShape): "state.getValue(LEVEL) == 0",
                        // "context.isAbove(shape, pos, true)" and "context.canStandOnFluid(level.getFluidState(pos.above()),
                        // state.getFluidState())" - which is no if the one above is lava too.
                        if (!(who.bottom > static_cast<double>(y) + 0.5 - 9.999999747378752e-6) ||
                            holds_lava(cells.at(x, y + 1, z)))
                            continue;
                        own_box = kLavaFloor;
                    } else if (LIKELY(who.snow == Who::kSnowNone) ||
                               physics::kMaterials[p >> physics::kMaterialShift].inside != physics::kInsidePowderSnow) {
                        // Powder snow, to somebody it is something to (PowderSnowBlock.getCollisionShape: see Who).
                        continue;
                    } else if (who.snow == Who::kSnowFalling) {
                        own_box = kSnowFalling;
                    } else if (who.snow == Who::kSnowAbove &&
                               !(who.bottom > static_cast<double>(y) + 1.0 - 9.999999747378752e-6)) {
                        continue;  // (isAbove: "entityBottom > pos.getY() + shape.max(Y) - 1.0E-5F")
                    }
                    kind = own_box ? physics::kShapeBox : physics::kShapeCube;
                } else if (UNLIKELY(kind == physics::kShapeGrid) && who.somebody &&
                           UNLIKELY(physics::kMaterials[p >> physics::kMaterialShift].flags & physics::kAskedShape)) {
                    if (who.placing) continue;  // "if (context.isPlacement()) return Shapes.empty()"
                    // ScaffoldingBlock.getCollisionShape: its whole shape (the table's) to who is above it and does not
                    // sneak; to who is not, the floor of a piece that hangs with nothing under it - if they are above
                    // that - and nothing else.
                    if (who.sneaks || !(who.bottom > static_cast<double>(y) + 1.0 - 9.999999747378752e-6)) {
                        const u32 at = s - block_info_of(s).first_state;
                        const bool bottom = at / proto::gen::props::scaffolding::kBottomStride % 2 == 0;
                        const u32 distance = at / proto::gen::props::scaffolding::kDistanceStride % 8;
                        if (!(distance != 0 && bottom && who.bottom > static_cast<double>(y) - 9.999999747378752e-6)) continue;
                        own_box = kScaffoldFloor;
                        kind = physics::kShapeBox;
                    }
                }
                if (type == 1 && !(p & physics::kLarge)) continue;
                if (type == 2) continue;
                Collider c;
                c.x = x, c.y = y, c.z = z;
                const double bx = static_cast<double>(x), by = static_cast<double>(y), bz = static_cast<double>(z);
                if (UNLIKELY(own_box != nullptr)) {
                    static constexpr unsigned long long kOneCell = 1;
                    if (!entity.made) make_box_shape(box, entity);
                    if (entity.empty) continue;
                    const Voxels own{{own_box, own_box + 2, own_box + 4}, {bx, by, bz}, {1, 1, 1}, &kOneCell};
                    if (!join_is_not_empty(own, entity.v)) continue;
                    c.box = {{bx, by, bz}, {1.0 + bx, own_box[3] + by, 1.0 + bz}};
                    c.shape = 0;
                } else if (kind == physics::kShapeCube) {
                    // if (blockShape == Shapes.block() && !box.intersects(x, y, z, x + 1, y + 1, z + 1)) continue;
                    c.box = {{bx, by, bz}, {bx + 1.0, by + 1.0, bz + 1.0}};
                    if (!intersects(box, c.box)) continue;
                    // (Powder snow has no shape of its own in the table: the block's is stone's.)
                    c.shape = !kLiteral
                                  ? u16{0}
                                  : static_cast<u16>(state::collision_of((p & physics::kShapeMask) == physics::kShapeNone
                                                                             ? static_cast<BlockState>(proto::gen::block::kStone)
                                                                             : s));
                } else {
                    // Shapes.joinIsNotEmpty(blockShape.move(pos), entityShape, BooleanOp.AND)
                    if (!entity.made) make_box_shape(box, entity);
                    if (entity.empty) continue;
                    const u32 shape = state::collision_of(s);
                    if (UNLIKELY(shape == state::kDynamicCollision)) {
                        // A box that stands in its block where BlockState.getOffset puts it (bamboo:
                        // "SHAPE_COLLISION.move(state.getOffset(pos))"; a speleothem's, by its state), moved to the block after
                        // that - an OffsetDoubleList of an OffsetDoubleList: (coordinate + offset) + block.
                        double off[3];
                        outline_offset(s, x, z, off);
                        const double* b = moved_collision_box(s);  // x0 x1 y0 y1 z0 z1
                        const double m[6] = {b[0] + off[0], b[1] + off[0], b[2] + off[1],
                                             b[3] + off[1], b[4] + off[2], b[5] + off[2]};
                        static constexpr unsigned long long kOneCell = 1;
                        const Voxels moved{{m, m + 2, m + 4}, {bx, by, bz}, {1, 1, 1}, &kOneCell};
                        if (!join_is_not_empty(moved, entity.v)) continue;
                        c.box = {{m[0] + bx, m[2] + by, m[4] + bz}, {m[1] + bx, m[3] + by, m[5] + bz}};
                        c.shape = 0;
                    } else if (!kLiteral && kind == physics::kShapeBox && entity.plain) {
                        const double* b = physics::kShapeCoords + physics::kShapes[shape].coords;  // x0 x1 y0 y1 z0 z1
                        c.box = {{b[0] + bx, b[2] + by, b[4] + bz}, {b[1] + bx, b[3] + by, b[5] + bz}};
                        if (!(cells_meet(c.box.min[0], c.box.max[0], box.min[0], box.max[0]) &&
                              cells_meet(c.box.min[1], c.box.max[1], box.min[1], box.max[1]) &&
                              cells_meet(c.box.min[2], c.box.max[2], box.min[2], box.max[2])))
                            continue;
                        c.shape = 0;
                    } else {
                        if (!join_is_not_empty(voxels_of(shape, x, y, z), entity.v)) continue;
                        if (!kLiteral && kind == physics::kShapeBox) {
                            const double* b = physics::kShapeCoords + physics::kShapes[shape].coords;
                            c.box = {{b[0] + bx, b[2] + by, b[4] + bz}, {b[1] + bx, b[3] + by, b[5] + bz}};
                            c.shape = 0;
                        } else {
                            c.box = {{bx, by, bz}, {bx + 1.0, by + 1.0, bz + 1.0}};
                            c.shape = static_cast<u16>(shape);
                        }
                    }
                }
                if (f(c)) return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------- Shapes.collide

// VoxelShape.collideX for a shape of one cell: how much of `d` along `a` the cell leaves to
// `m`. What vanilla finds by findIndex over two coordinates is written out: the cell is in the
// way only if `m` overlaps it across (by more than the margin) and lies wholly in front of it.
ALWAYS_INLINE double collide_cell(const Aabb& s, const Aabb& m, u32 a, double d) {
    const u32 b = (a + 1) % 3, c = (a + 2) % 3;
    if (!(m.min[b] + kEps < s.max[b] && m.max[b] - kEps >= s.min[b] && m.min[c] + kEps < s.max[c] && m.max[c] - kEps >= s.min[c]))
        return d;
    if (d > 0) {
        if (m.max[a] - kEps < s.min[a]) {
            const double nd = s.min[a] - m.max[a];
            if (!(nd < -kEps)) d = nd < d ? nd : d;  // Math.min
        }
    } else if (d < 0) {
        if (m.min[a] + kEps >= s.max[a]) {
            const double nd = s.max[a] - m.min[a];
            if (!(nd > kEps)) d = nd > d ? nd : d;  // Math.max
        }
    }
    return d;
}

// VoxelShape.collideX: the first full cell in front of `m`, among the cells it overlaps across.
NOINLINE double collide_grid(const Voxels& s, const Aabb& m, u32 a, double d) {
    const u32 b = (a + 1) % 3, c = (a + 2) % 3;
    const double max_a = m.max[a], min_a = m.min[a];
    const i32 a_min = find_index(s, a, min_a + kEps), a_max = find_index(s, a, max_a - kEps);
    const i32 b_min = std::max(0, find_index(s, b, m.min[b] + kEps));
    const i32 b_max = std::min(static_cast<i32>(s.n[b]), find_index(s, b, m.max[b] - kEps) + 1);
    const i32 c_min = std::max(0, find_index(s, c, m.min[c] + kEps));
    const i32 c_max = std::min(static_cast<i32>(s.n[c]), find_index(s, c, m.max[c] - kEps) + 1);
    const i32 a_size = static_cast<i32>(s.n[a]);
    i32 idx[3];
    if (d > 0) {
        for (i32 i = a_max + 1; i < a_size; ++i)
            for (i32 j = b_min; j < b_max; ++j)
                for (i32 k = c_min; k < c_max; ++k) {
                    idx[a] = i, idx[b] = j, idx[c] = k;
                    if (!s.full(idx[0], idx[1], idx[2])) continue;
                    const double nd = s.at(a, static_cast<u32>(i)) - max_a;
                    if (!(nd < -kEps)) d = nd < d ? nd : d;
                    return d;
                }
    } else if (d < 0) {
        for (i32 i = a_min - 1; i >= 0; --i)
            for (i32 j = b_min; j < b_max; ++j)
                for (i32 k = c_min; k < c_max; ++k) {
                    idx[a] = i, idx[b] = j, idx[c] = k;
                    if (!s.full(idx[0], idx[1], idx[2])) continue;
                    const double nd = s.at(a, static_cast<u32>(i + 1)) - min_a;
                    if (!(nd > kEps)) d = nd > d ? nd : d;
                    return d;
                }
    }
    return d;
}

// WorldBorder.getCollisionShape: "Shapes.join(Shapes.INFINITY, Shapes.box(...), BooleanOp.ONLY_FIRST)" - three cells by three,
// each as high as there is height, and all of them full but the one in the middle.
struct BorderShape {
    static constexpr double kEnd = std::numeric_limits<double>::infinity();
    static constexpr unsigned long long kCells = 0b111'101'111;
    double x[4], y[2], z[4];
    explicit BorderShape(const Aabb& hole)
        : x{-kEnd, hole.min[0], hole.max[0], kEnd}, y{-kEnd, kEnd}, z{-kEnd, hole.min[2], hole.max[2], kEnd} {}
    Voxels voxels() const { return {{x, y, z}, {0.0, 0.0, 0.0}, {3, 1, 3}, &kCells}; }
};
Aabb hole_of(const Border& border) {
    const Border::Hole& h = border.hole();
    return {{h.x0, -BorderShape::kEnd, h.z0}, {h.x1, BorderShape::kEnd, h.z1}};
}
NOINLINE double collide_border(const Aabb& hole, const Aabb& moving, u32 axis, double d) {
    const BorderShape shape(hole);
    return collide_grid(shape.voxels(), moving, axis, d);
}

// Shapes.collide(axis, moving, shapes, distance)
ALWAYS_INLINE double collide_axis(std::span<const Collider> colliders, const Aabb& moving, u32 axis, double d) {
    for (const Collider& c : colliders) {
        if (std::fabs(d) < kEps) return 0.0;
        if (UNLIKELY(c.shape == Collider::kBorder)) {
            d = collide_border(c.box, moving, axis, d);
            continue;
        }
        d = LIKELY(c.shape == 0) ? collide_cell(c.box, moving, axis, d)
                                 : collide_grid(voxels_of(c.shape, c.x, c.y, c.z), moving, axis, d);
    }
    return d;
}

// Entity.collideWithShapes
ALWAYS_INLINE void collide_with_shapes(const double move[3], const Aabb& box, std::span<const Collider> colliders,
                                       double out[3]) {
    if (colliders.empty()) {
        out[0] = move[0], out[1] = move[1], out[2] = move[2];
        return;
    }
    out[0] = out[1] = out[2] = 0.0;  // Vec3.ZERO
    // Direction.axisStepOrder: y, then x before z unless z is the longer.
    const bool z_first = std::fabs(move[0]) < std::fabs(move[2]);
    const u32 order[3] = {1, z_first ? 2u : 0u, z_first ? 0u : 2u};
    for (const u32 axis : order) {
        if (move[axis] == 0) continue;
        out[axis] = collide_axis(colliders, moved(box, out[0], out[1], out[2]), axis, move[axis]);
    }
}

// The y coordinates of a collider (VoxelShape.getCoords(Axis.Y)), in ascending order.
template <class F>
ALWAYS_INLINE void for_each_y(const Collider& c, F&& f) {
    if (LIKELY(c.shape == 0)) {
        if (f(c.box.min[1])) return;
        f(c.box.max[1]);
        return;
    }
    const Voxels v = voxels_of(c.shape, c.x, c.y, c.z);
    for (u32 i = 0; i <= v.n[1]; ++i)
        if (f(v.at(1, i))) return;
}

// Entity.collectCandidateStepUpHeights: every height a collider's grid has between the feet and
// `max_step` above them, but the one the plain move already ended at. A set, sorted.
u32 step_heights(const Aabb& grounded, std::span<const Collider> colliders, float max_step, float skip, float out[], u32 cap) {
    u32 n = 0;
    for (const Collider& c : colliders) {
        if (UNLIKELY(c.shape == Collider::kBorder)) continue;  // (its two are below all feet and above every step)
        for_each_y(c, [&](double coord) {
            const float relative = static_cast<float>(coord - grounded.min[1]);
            if (relative < 0.0f || relative == skip) return false;
            if (relative > max_step) return true;
            for (u32 i = 0; i < n; ++i)  // FloatArraySet: by Float.floatToIntBits
                if (std::bit_cast<u32>(out[i]) == std::bit_cast<u32>(relative)) return false;
            if (n < cap) out[n++] = relative;
            return false;
        });
    }
    std::sort(out, out + n, [](float a, float b) {  // FloatArrays.unstableSort: Float.compare, -0 before 0
        return a < b || (a == b && std::signbit(a) && !std::signbit(b));
    });
    return n;
}

inline constexpr u32 kMaxStepHeights = 64;

template <bool kLiteral>
ALWAYS_INLINE void collide_impl(const Dimension& w, const Aabb& box, const double move[3], float max_up_step, bool on_ground,
                                double out[3], std::vector<Collider>& colliders, std::vector<Collider>& step_colliders, u32 near,
                                Who who, std::span<const Aabb> walls, const double* source) {
    out[0] = move[0], out[1] = move[1], out[2] = move[2];
    if (move[0] * move[0] + move[1] * move[1] + move[2] * move[2] == 0) return;  // movement.lengthSqr() == 0
    // collectCollidersIgnoringWorldBorder: "entityColliders" - the same ones of the move and of the step up, each
    // "Shapes.create(entity.getBoundingBox())" -, the world border (for all the method's name:
    // "worldBorder.isInsideCloseToBorder( source, boundingBox)", of each of the two boxes), then the blocks'.
    const auto begin = [&](std::vector<Collider>& list, const Aabb& all) {
        list.clear();
        for (const Aabb& wall : walls) list.push_back({wall, 0, 0, 0, 0});
        if (UNLIKELY(source != nullptr) &&
            w.border().close_to(source[0], source[2], all.max[0] - all.min[0], all.max[2] - all.min[2]))
            list.push_back({hole_of(w.border()), 0, 0, 0, Collider::kBorder});
    };
    // collideBoundingBox
    const Aabb way = expand_towards(box, move[0], move[1], move[2]);
    begin(colliders, way);
    block_collisions<kLiteral>(w, way, near, who, [&](const Collider& c) {
        colliders.push_back(c);
        return false;
    });
    collide_with_shapes(move, box, colliders, out);

    const bool x_hit = move[0] != out[0], y_hit = move[1] != out[1], z_hit = move[2] != out[2];
    const bool on_ground_after = y_hit && move[1] < 0;
    if (!(max_up_step > 0.0f && (on_ground_after || on_ground) && (x_hit || z_hit))) return;

    // Stepping up: from where the plain move left it on the ground, try every height the
    // colliders around offer, lowest first; the first that gets further sideways is taken.
    const Aabb grounded = on_ground_after ? moved(box, 0.0, out[1], 0.0) : box;
    Aabb area = expand_towards(grounded, move[0], static_cast<double>(max_up_step), move[2]);
    if (!on_ground_after) area = expand_towards(area, 0.0, -9.999999747378752e-6, 0.0);
    begin(step_colliders, area);
    block_collisions<kLiteral>(w, area, near, who, [&](const Collider& c) {
        step_colliders.push_back(c);
        return false;
    });
    float heights[kMaxStepHeights];
    const u32 n = step_heights(grounded, step_colliders, max_up_step, static_cast<float>(out[1]), heights, kMaxStepHeights);
    const double flat2 = out[0] * out[0] + out[2] * out[2];
    for (u32 i = 0; i < n; ++i) {
        const double attempt[3] = {move[0], static_cast<double>(heights[i]), move[2]};
        double stepped[3];
        collide_with_shapes(attempt, grounded, step_colliders, stepped);
        if (stepped[0] * stepped[0] + stepped[2] * stepped[2] > flat2) {
            const double to_ground = box.min[1] - grounded.min[1];
            out[0] = stepped[0] + -0.0;  // Vec3.subtract(0, distanceToGround, 0) is add(-0.0, -d, -0.0)
            out[1] = stepped[1] + -to_ground;
            out[2] = stepped[2] + -0.0;
            return;
        }
    }
}

template <bool kLiteral>
ALWAYS_INLINE bool supporting_impl(const Dimension& w, const Aabb& box, double x, double y, double z, i32 out[3], u32 near,
                                   Who who = {}) {
    bool found = false;
    double best = std::numeric_limits<double>::max();
    block_collisions<kLiteral>(w, box, near, who, [&](const Collider& c) {
        // BlockPos.distToCenterSqr(position)
        const double dx = static_cast<double>(c.x) + 0.5 - x, dy = static_cast<double>(c.y) + 0.5 - y,
                     dz = static_cast<double>(c.z) + 0.5 - z;
        const double dist = dx * dx + dy * dy + dz * dz;
        // As near as the nearest so far: the one Vec3i.compareTo puts last stays (y, then z, then x).
        const bool later = !found || (out[1] != c.y ? out[1] < c.y : out[2] != c.z ? out[2] < c.z : out[0] < c.x);
        if (dist < best || (dist == best && later)) {
            found = true;
            best = dist;
            out[0] = c.x, out[1] = c.y, out[2] = c.z;
        }
        return false;
    });
    return found;
}

template <bool kLiteral>
ALWAYS_INLINE double spawn_offset_impl(const Dimension& w, i32 x, i32 y, i32 z, bool moved_up, const Aabb& box,
                                       std::vector<Collider>& colliders, std::span<const Aabb> walls) {
    // new AABB(spawnPos), and the block under it as well when moved up
    const double bx = static_cast<double>(x), by = static_cast<double>(y), bz = static_cast<double>(z);
    Aabb cells{{bx, by, bz}, {bx + 1.0, by + 1.0, bz + 1.0}};
    if (moved_up) cells = expand_towards(cells, 0.0, -1.0, 0.0);
    colliders.clear();
    for (const Aabb& wall : walls) colliders.push_back({wall, 0, 0, 0, 0});  // CollisionGetter.getCollisions: entities first
    block_collisions<kLiteral>(w, cells, kAskSections, Who{}, [&](const Collider& c) {
        colliders.push_back(c);
        return false;
    });
    return 1.0 + collide_axis(colliders, box, 1, moved_up ? -2.0 : -1.0);
}

}  // namespace

void collide(const Dimension& w, const Aabb& box, const double move[3], float max_up_step, bool on_ground, double out[3],
             CollideScratch& scratch, u32 near, Who who, std::span<const Aabb> walls, const double* source) {
    collide_impl<false>(w, box, move, max_up_step, on_ground, out, scratch.colliders, scratch.step_colliders, near, who, walls,
                        source);
}

bool border_meets(const Border& border, double x, double z, const Aabb& box) {
    if (LIKELY(!border.close_to(x, z, box.max[0] - box.min[0], box.max[2] - box.min[2]))) return false;
    const BorderShape shape(hole_of(border));
    BoxShape asked;
    make_box_shape(box, asked);
    return !asked.empty && join_is_not_empty(shape.voxels(), asked.v);
}

bool no_collision(const Dimension& w, const Aabb& box, u32 near, Who who) {
    return !block_collisions<false>(w, box, near, who, [](const Collider&) { return true; });
}

bool boxes_join(const Aabb& shape, const Aabb& box) {
    return cells_meet(shape.min[0], shape.max[0], box.min[0], box.max[0]) &&
           cells_meet(shape.min[1], shape.max[1], box.min[1], box.max[1]) &&
           cells_meet(shape.min[2], shape.max[2], box.min[2], box.max[2]);
}

bool collides_anew(const Dimension& w, const Aabb& box, const Aabb& old, u32 near, Who who) {
    BoxShape was;
    const auto met_before = [&](const Collider& c) {
        if (c.shape != 0) return join_is_not_empty(voxels_of(c.shape, c.x, c.y, c.z), was.v);
        if (LIKELY(was.plain)) return boxes_join(c.box, old);
        static constexpr unsigned long long kOneCell = 1;
        const double coords[6] = {c.box.min[0], c.box.max[0], c.box.min[1], c.box.max[1], c.box.min[2], c.box.max[2]};
        return join_is_not_empty({{coords, coords + 2, coords + 4}, {0.0, 0.0, 0.0}, {1, 1, 1}, &kOneCell}, was.v);
    };
    return block_collisions<false>(w, box, near, who, [&](const Collider& c) {
        if (!was.made) make_box_shape(old, was);
        if (was.empty) return true;
        if (LIKELY(met_before(c))) return false;
        // What a piston is moving, and a shulker box whose lid is not down, are one shape of several boxes, and each of those
        // came here by itself: one it was in already is one of a shape it was in.
        const BlockState s = w.block(c.x, c.y, c.z);
        if (LIKELY(!(physics::kMaterials[physics::kState[s] >> physics::kMaterialShift].flags & physics::kMovingShape)))
            return true;
        double boxes[Dimension::kMovingBoxes][6];
        const i32 count = w.moving_shape(c.x, c.y, c.z, s, boxes);
        for (i32 i = 0; i < count; ++i) {
            Collider part = c;
            part.box = {{boxes[i][0], boxes[i][1], boxes[i][2]}, {boxes[i][3], boxes[i][4], boxes[i][5]}};
            if (met_before(part)) return false;
        }
        return true;
    });
}

Reach collision_reach(const Dimension& w, i32 x, i32 y, i32 z) {
    Reach r;
    const double bx = x, by = y, bz = z;
    // (Its whole shape, and so whatever of it is over the block's own cube - a fence's, a wall's: only that it meets the cube.)
    block_collisions<false>(w, {{bx, by, bz}, {bx + 1.0, by + 1.0, bz + 1.0}}, kAskSections, Who{}, [&](const Collider& c) {
        if (c.x != x || c.y != y || c.z != z) return false;
        if (c.shape == 0) {
            r.low = std::min(r.low, c.box.min[1] - by), r.high = std::max(r.high, c.box.max[1] - by);
            return false;
        }
        const Voxels v = voxels_of(c.shape, 0, 0, 0);
        for (u32 vx = 0; vx < v.n[0]; ++vx)
            for (u32 vy = 0; vy < v.n[1]; ++vy)
                for (u32 vz = 0; vz < v.n[2]; ++vz)
                    if (v.full(static_cast<i32>(vx), static_cast<i32>(vy), static_cast<i32>(vz)))
                        r.low = std::min(r.low, v.at(1, vy)), r.high = std::max(r.high, v.at(1, vy + 1));
        return false;
    });
    return r;
}

void block_collision_boxes(const Dimension& w, const Aabb& box, std::vector<Aabb>& out, Who who, bool within) {
    const auto outside = [&](double x0, double z0, double x1, double z1) {
        return within && UNLIKELY(!w.border().within_box(x0, z0, x1, z1));
    };
    block_collisions<false>(w, box, kAskSections, who, [&](const Collider& c) {
        if (c.shape == 0) {
            if (!outside(c.box.min[0], c.box.min[2], c.box.max[0], c.box.max[2])) out.push_back(c.box);
            return false;
        }
        const Voxels v = voxels_of(c.shape, c.x, c.y, c.z);
        if (outside(shape_min(v, 0), shape_min(v, 2), shape_max(v, 0), shape_max(v, 2))) return false;
        for (u32 x = 0; x < v.n[0]; ++x)
            for (u32 y = 0; y < v.n[1]; ++y)
                for (u32 z = 0; z < v.n[2]; ++z)
                    if (v.full(static_cast<i32>(x), static_cast<i32>(y), static_cast<i32>(z)))
                        out.push_back({{v.at(0, x), v.at(1, y), v.at(2, z)}, {v.at(0, x + 1), v.at(1, y + 1), v.at(2, z + 1)}});
        return false;
    });
}

bool supporting_block(const Dimension& w, const Aabb& box, double x, double y, double z, i32 out[3], u32 near, Who who) {
    return supporting_impl<false>(w, box, x, y, z, out, near, who);
}

double spawn_offset(const Dimension& w, i32 x, i32 y, i32 z, bool moved_up, const Aabb& box, CollideScratch& scratch,
                    std::span<const Aabb> walls) {
    return spawn_offset_impl<false>(w, x, y, z, moved_up, box, scratch.colliders, walls);
}

bool block_meets(const Dimension& w, BlockState s, i32 x, i32 y, i32 z, const Aabb& box) {
    const u32 p = physics::kState[s];
    const u32 kind = p & physics::kShapeMask;
    static constexpr unsigned long long kOneCell = 1;
    BoxShape asked;
    // (A shape that is its block entity's: see block_collisions, whose cases these are.)
    if (UNLIKELY((p & 6) == physics::kLarge) &&
        (physics::kMaterials[p >> physics::kMaterialShift].flags & physics::kMovingShape)) {
        double boxes[Dimension::kMovingBoxes][6];
        const i32 count = w.moving_shape(x, y, z, s, boxes);
        if (count != Dimension::kTableShape || kind == physics::kShapeNone) {
            if (count <= 0) return false;
            make_box_shape(box, asked);
            if (asked.empty) return false;
            for (i32 i = 0; i < count; ++i) {
                const double* b = boxes[i];
                const double coords[6] = {b[0], b[3], b[1], b[4], b[2], b[5]};
                if (join_is_not_empty({{coords, coords + 2, coords + 4}, {0.0, 0.0, 0.0}, {1, 1, 1}, &kOneCell}, asked.v))
                    return true;
            }
            return false;
        }
    }
    if (kind == physics::kShapeNone) return false;
    make_box_shape(box, asked);
    if (asked.empty) return false;
    const double bx = static_cast<double>(x), by = static_cast<double>(y), bz = static_cast<double>(z);
    const u32 shape = state::collision_of(s);
    if (UNLIKELY(shape == state::kDynamicCollision)) {  // (moved by where it stands: bamboo, a speleothem)
        double off[3];
        outline_offset(s, x, z, off);
        const double* b = moved_collision_box(s);
        const double m[6] = {b[0] + off[0], b[1] + off[0], b[2] + off[1], b[3] + off[1], b[4] + off[2], b[5] + off[2]};
        return join_is_not_empty({{m, m + 2, m + 4}, {bx, by, bz}, {1, 1, 1}, &kOneCell}, asked.v);
    }
    if (LIKELY(kind == physics::kShapeCube && asked.plain))
        return cells_meet(0.0 + bx, 1.0 + bx, box.min[0], box.max[0]) && cells_meet(0.0 + by, 1.0 + by, box.min[1], box.max[1]) &&
               cells_meet(0.0 + bz, 1.0 + bz, box.min[2], box.max[2]);
    return join_is_not_empty(voxels_of(shape, x, y, z), asked.v);
}

namespace slow {

void collide(const Dimension& w, const Aabb& box, const double move[3], float max_up_step, bool on_ground, double out[3],
             std::span<const Aabb> walls, const double* source) {
    std::vector<Collider> colliders, step_colliders;
    collide_impl<true>(w, box, move, max_up_step, on_ground, out, colliders, step_colliders, kAskSections, {}, walls, source);
}

bool no_collision(const Dimension& w, const Aabb& box) {
    return !block_collisions<true>(w, box, kAskSections, Who{}, [](const Collider&) { return true; });
}

bool supporting_block(const Dimension& w, const Aabb& box, double x, double y, double z, i32 out[3]) {
    return supporting_impl<true>(w, box, x, y, z, out, kAskSections);
}

double spawn_offset(const Dimension& w, i32 x, i32 y, i32 z, bool moved_up, const Aabb& box) {
    std::vector<Collider> colliders;
    return spawn_offset_impl<true>(w, x, y, z, moved_up, box, colliders, {});
}

}  // namespace slow

// ---------------------------------------------------------------------------- lines

std::span<const Box> collision_boxes_now(const Dimension& w, BlockState s, i32 x, i32 y, i32 z, NowBoxes& own) {
    const u32 p = physics::kState[s];
    // (block_collisions has the same question.)
    if (UNLIKELY((p & 6) == physics::kLarge) &&
        (physics::kMaterials[p >> physics::kMaterialShift].flags & physics::kMovingShape)) {
        double boxes[Dimension::kMovingBoxes][6];
        const i32 count = w.moving_shape(x, y, z, s, boxes);
        if (count != Dimension::kTableShape) {
            const double at[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
            for (i32 i = 0; i < count; ++i)
                for (u32 a = 0; a < 3; ++a)
                    own[static_cast<usize>(i)].min[a] = boxes[i][a] - at[a],
                    own[static_cast<usize>(i)].max[a] = boxes[i][3 + a] - at[a];
            return {own.data(), static_cast<usize>(std::max(count, 0))};
        }
    }
    return collision_boxes_at(s, x, z, own[0]);
}

namespace {

// BlockGetter.clip: does the line from `from` to `to` hit a block? `boxes_of(state, x, y, z)` gives
// the shape the block there has for this kind of line - or the fluid in it - as boxes in block
// coordinates.
template <class Shape>
ALWAYS_INLINE bool clip_impl(const Dimension& w, const double from[3], const double to[3], Shape&& boxes_of) {
    if (from[0] == to[0] && from[1] == to[1] && from[2] == to[2]) return false;
    const double d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    // VoxelShape.clip: a line that starts inside the shape hits it at once...
    const double probe[3] = {from[0] + d[0] * 0.001, from[1] + d[1] * 0.001, from[2] + d[2] * 0.001};
    const bool long_enough = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] >= kEps;
    const auto hits_block = [&](i32 x, i32 y, i32 z) {
        const BlockState s = w.block(x, y, z);
        if (LIKELY(s == kAir) || !long_enough) return false;
        for (const Box& b : boxes_of(s, x, y, z)) {
            const double lo[3] = {x + b.min[0], y + b.min[1], z + b.min[2]}, hi[3] = {x + b.max[0], y + b.max[1], z + b.max[2]};
            if (probe[0] >= lo[0] && probe[0] < hi[0] && probe[1] >= lo[1] && probe[1] < hi[1] && probe[2] >= lo[2] &&
                probe[2] < hi[2])
                return true;
            // ...and otherwise where it enters through a face (AABB.clip: getDirection, clipPoint).
            for (u32 a = 0; a < 3; ++a) {
                if (!(std::fabs(d[a]) > kEps)) continue;
                const double t = ((d[a] > 0 ? lo[a] : hi[a]) - from[a]) / d[a];
                if (!(t > 0 && t < 1)) continue;
                const u32 u = (a + 1) % 3, v = (a + 2) % 3;
                const double pu = from[u] + t * d[u], pv = from[v] + t * d[v];
                if (pu > lo[u] - kEps && pu < hi[u] + kEps && pv > lo[v] - kEps && pv < hi[v] + kEps) return true;
            }
        }
        return false;
    };
    // BlockGetter.traverseBlocks: both ends pulled a hair towards each other, then cell by cell.
    double a[3], b[3];
    for (u32 k = 0; k < 3; ++k) {
        a[k] = from[k] + -kEps * (to[k] - from[k]);
        b[k] = to[k] + -kEps * (from[k] - to[k]);
    }
    i32 cell[3] = {floor_i(a[0]), floor_i(a[1]), floor_i(a[2])};
    if (hits_block(cell[0], cell[1], cell[2])) return true;
    i32 sign[3];
    double t_delta[3], t[3];
    for (u32 k = 0; k < 3; ++k) {
        const double dk = b[k] - a[k];
        sign[k] = dk > 0 ? 1 : dk < 0 ? -1 : 0;
        t_delta[k] = sign[k] == 0 ? 1.7976931348623157e308 : static_cast<double>(sign[k]) / dk;
        const double frac = a[k] - std::floor(a[k]);  // Mth.frac
        t[k] = t_delta[k] * (sign[k] > 0 ? 1.0 - frac : frac);
    }
    while (t[0] <= 1.0 || t[1] <= 1.0 || t[2] <= 1.0) {
        const u32 k = t[0] < t[1] ? (t[0] < t[2] ? 0u : 2u) : (t[1] < t[2] ? 1u : 2u);
        cell[k] += sign[k];
        t[k] += t_delta[k];
        if (hits_block(cell[0], cell[1], cell[2])) return true;
    }
    return false;
}

constexpr Box kFullBlock[1] = {{{0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}}};

// Direction.getApproximateNearest: the direction a vector points along most - in floats, and of
// two as good the first in Direction's order.
u32 nearest_direction(double dx, double dy, double dz) {
    const float v[3] = {static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz)};
    u32 best = kNorth;
    float highest = 1.4e-45f;  // Float.MIN_VALUE
    for (u32 dir = 0; dir < 6; ++dir) {
        const float dot = v[0] * static_cast<float>(kStepX[dir]) + v[1] * static_cast<float>(kStepY[dir]) +
                          v[2] * static_cast<float>(kStepZ[dir]);
        if (dot > highest) highest = dot, best = dir;
    }
    return best;
}

// VoxelShape.clip(from, to, pos) for a shape that is these boxes in the cell (x, y, z): a look
// that begins in it (a thousandth of its way along) is stopped there, facing back; else where
// it first goes in through a side (AABB.clip over the boxes: getDirection, clipPoint). `moved`:
// by how much the shape is moved in its cell (VoxelShape.move: BlockState.getOffset).
bool clip_shape(std::span<const Box> boxes, i32 x, i32 y, i32 z, const double from[3], const double to[3], ClipHit& out,
                const double* moved = nullptr) {
    if (boxes.empty()) return false;
    const double d[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
    if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 1.0e-7) return false;
    const double origin[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
    const double probe[3] = {from[0] + d[0] * 0.001, from[1] + d[1] * 0.001, from[2] + d[2] * 0.001};
    static constexpr double kStill[3] = {0.0, 0.0, 0.0};
    const double* off = moved ? moved : kStill;
    for (const Box& b : boxes) {  // isFullWide(findIndex(...)): the cell of the shape's grid the point is in is one of a box
        bool in = true;
        for (u32 a = 0; a < 3; ++a)
            in = in && probe[a] - origin[a] >= b.min[a] + off[a] && probe[a] - origin[a] < b.max[a] + off[a];
        if (!in) continue;
        out = {true, true, static_cast<u8>(nearest_direction(d[0], d[1], d[2]) ^ 1), x, y, z, {probe[0], probe[1], probe[2]}};
        return true;
    }
    static constexpr u8 kLow[3] = {kWest, kDown, kNorth}, kHigh[3] = {kEast, kUp, kSouth};
    double scale = 1.0;
    i32 face = -1;
    for (const Box& b : boxes) {
        double lo[3], hi[3];
        for (u32 a = 0; a < 3; ++a)
            lo[a] = (b.min[a] + off[a]) + origin[a], hi[a] = (b.max[a] + off[a]) + origin[a];  // AABB.move(pos)
        for (u32 a = 0; a < 3; ++a) {
            const u32 u = (a + 1) % 3, v = (a + 2) % 3;
            double point;
            u8 side;
            if (d[a] > 1.0e-7)
                point = lo[a], side = kLow[a];
            else if (d[a] < -1.0e-7)
                point = hi[a], side = kHigh[a];
            else
                continue;
            const double t = (point - from[a]) / d[a];
            const double pu = from[u] + t * d[u], pv = from[v] + t * d[v];
            if (0 < t && t < scale && lo[u] - 1.0e-7 < pu && pu < hi[u] + 1.0e-7 && lo[v] - 1.0e-7 < pv && pv < hi[v] + 1.0e-7)
                scale = t, face = side;
        }
    }
    if (face < 0) return false;
    out = {true, false, static_cast<u8>(face), x, y, z, {from[0] + scale * d[0], from[1] + scale * d[1], from[2] + scale * d[2]}};
    return true;
}

}  // namespace

ClipHit clip(const Dimension& w, const double from[3], const double to[3], ClipBlock shape, ClipFluid fluid) {
    ClipHit found;
    if (from[0] == to[0] && from[1] == to[1] && from[2] == to[2]) return found;
    const auto distance = [&](const ClipHit& h) {
        const double dx = h.at[0] - from[0], dy = h.at[1] - from[1], dz = h.at[2] - from[2];
        return dx * dx + dy * dy + dz * dz;
    };
    // BlockGetter.clip's function of a cell: the block's outline (clipWithInteractionOverride: the
    // face is the interaction shape's where that is met sooner), the fluid's shape, the nearer.
    const auto cell_hit = [&](i32 x, i32 y, i32 z) {
        const BlockState s = w.block(x, y, z);
        if (LIKELY(s == kAir)) return false;
        ClipHit block, liquid, inner;
        bool dynamic = false;
        std::span<const Box> boxes = shape == ClipBlock::kOutline  ? outline_boxes(s)
                                     : shape == ClipBlock::kVisual ? visual_boxes(s, dynamic)
                                                                   : collision_boxes(s, dynamic);
        // (What vanilla moves by where the block stands is moved: an outline, a flower's, and the shape that stops a body -
        // bamboo's, a dripstone's -, which is what is seen of those, too: BlockBehaviour.getVisualShape.)
        // (And what its block entity says of its shape: a shulker box's lid is seen, too - ShulkerBoxBlock.getShape -, a block
        // that a piston moves has no outline.)
        NowBoxes own;
        if (UNLIKELY(dynamic || (physics::kState[s] & 6) == physics::kLarge) && (shape != ClipBlock::kOutline || !boxes.empty()))
            if (dynamic || (physics::kMaterials[physics::kState[s] >> physics::kMaterialShift].flags & physics::kMovingShape))
                boxes = collision_boxes_now(w, s, x, y, z, own);
        double moved[3];
        const bool moves = shape == ClipBlock::kOutline && outline_offset(s, x, z, moved);
        if (clip_shape(boxes, x, y, z, from, to, block, moves ? moved : nullptr) &&
            clip_shape(interaction_boxes(s), x, y, z, from, to, inner) && distance(inner) < distance(block))
            block.face = inner.face;
        if (const FluidState f = fluid_of(s); UNLIKELY(f) && fluid != ClipFluid::kNone) {
            const bool picked = fluid == ClipFluid::kAny || (fluid == ClipFluid::kSourceOnly && fluid_source(f)) ||
                                (fluid == ClipFluid::kWater && fluid_family(f) == fluid::kWaterFamily);
            if (picked) {
                const Box surface{{0.0, 0.0, 0.0}, {1.0, static_cast<double>(fluid_height(w, f, x, y, z)), 1.0}};
                clip_shape({&surface, 1}, x, y, z, from, to, liquid);
            }
        }
        if (!block.hit && !liquid.hit) return false;
        const double far = 1.7976931348623157e308;
        found = (block.hit ? distance(block) : far) <= (liquid.hit ? distance(liquid) : far) ? block : liquid;
        return true;
    };
    // BlockGetter.traverseBlocks: both ends pulled a hair towards each other, then cell by cell.
    double a[3], b[3];
    for (u32 k = 0; k < 3; ++k) {
        a[k] = from[k] + -kEps * (to[k] - from[k]);
        b[k] = to[k] + -kEps * (from[k] - to[k]);
    }
    i32 cell[3] = {floor_i(a[0]), floor_i(a[1]), floor_i(a[2])};
    if (cell_hit(cell[0], cell[1], cell[2])) return found;
    i32 sign[3];
    double t_delta[3], t[3];
    for (u32 k = 0; k < 3; ++k) {
        const double dk = b[k] - a[k];
        sign[k] = dk > 0 ? 1 : dk < 0 ? -1 : 0;
        t_delta[k] = sign[k] == 0 ? 1.7976931348623157e308 : static_cast<double>(sign[k]) / dk;
        const double frac = a[k] - std::floor(a[k]);  // Mth.frac
        t[k] = t_delta[k] * (sign[k] > 0 ? 1.0 - frac : frac);
    }
    for (u32 left = kFarthestLook; left != 0 && (t[0] <= 1.0 || t[1] <= 1.0 || t[2] <= 1.0); --left) {
        const u32 k = t[0] < t[1] ? (t[0] < t[2] ? 0u : 2u) : (t[1] < t[2] ? 1u : 2u);
        cell[k] += sign[k];
        t[k] += t_delta[k];
        if (cell_hit(cell[0], cell[1], cell[2])) return found;
    }
    return found;
}

ClipHit clip_to_border(const Dimension& w, const double from[3], const double to[3]) {
    ClipHit hit = clip(w, from, to, ClipBlock::kCollider, ClipFluid::kNone);
    const Border& border = w.border();
    const double* const end = hit.hit ? hit.at : to;  // (BlockHitResult.miss is at the end of the way)
    if (LIKELY(border.within(end[0], end[2])) || !border.within(from[0], from[2])) return hit;
    const double d[3] = {end[0] - from[0], end[1] - from[1], end[2] - from[2]};
    ClipHit met;
    met.hit = met.border = true;
    met.face = static_cast<u8>(nearest_direction(d[0], d[1], d[2]));  // (the way it went, and no side that was met)
    met.at[0] = border.clamp_x(end[0]), met.at[1] = end[1], met.at[2] = border.clamp_z(end[2]);
    met.x = floor_i(met.at[0]), met.y = floor_i(met.at[1]), met.z = floor_i(met.at[2]);
    return met;
}

bool clip_hits(const Dimension& w, const double from[3], const double to[3]) {
    NowBoxes own;
    return clip_impl(w, from, to, [&](BlockState s, i32 x, i32 y, i32 z) { return collision_boxes_now(w, s, x, y, z, own); });
}

bool clip_hits_fall_resetting(const Dimension& w, const double from[3], const double to[3], FallsThrough portals) {
    // Asked every tick of everything that falls fast, and there is next to never such a block
    // near: the sections the line passes through say so without a block being read.
    if (!(w.holds(floor_i(std::min(from[0], to[0])) - 1, floor_i(std::min(from[1], to[1])) - 1,
                  floor_i(std::min(from[2], to[2])) - 1, floor_i(std::max(from[0], to[0])) + 1,
                  floor_i(std::max(from[1], to[1])) + 1, floor_i(std::max(from[2], to[2])) + 1) &
          (Dimension::kFallBlocks | Dimension::kFluids |
           (portals == FallsThrough::kPortals ? 0 : Dimension::kEntityBlocks))))  // (a portal is told who is in it)
        return false;
    namespace blk = proto::gen::block;
    const auto portal = [&](BlockState s) {
        const u32 block = block_of(s);
        return block == block_of(blk::kEndPortal) || block == block_of(blk::kEndGateway) ||
               (portals == FallsThrough::kNone && block == block_of(blk::kNetherPortal));
    };
    // ClipContext.Fluid.WATER: the water of a cell is hit too, as high as it stands in it. (Vanilla
    // keeps the shape of a fluid state as it was first asked for - FlowingFluid.getShape, a map by
    // state - so whether a cell under more water counts as full there depends on what was asked
    // before; here it is what the cell is.)
    Box water{{0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}};
    return clip_impl(w, from, to, [&](BlockState s, i32 x, i32 y, i32 z) {
        if (physics::kMaterials[physics::kState[s] >> physics::kMaterialShift].flags & physics::kFallResetting)
            return std::span<const Box>(kFullBlock, 1u);
        if (UNLIKELY(portals != FallsThrough::kPortals) && portal(s)) return std::span<const Box>(kFullBlock, 1u);
        if (!holds_water(s)) return std::span<const Box>();
        water.max[1] = static_cast<double>(fluid_height(w, fluid_of(s), x, y, z));
        return std::span<const Box>(&water, 1u);
    });
}

// ---------------------------------------------------------------------------- explosions

// WitherBoss.canDestroy: "!state.isAir() && !state.is(BlockTags.WITHER_IMMUNE)".
bool wither_breaks(BlockState state) {
    if (is_air(state)) return false;
    const auto& immune = proto::gen::attached::kWitherImmune;
    return std::find(std::begin(immune), std::end(immune), block_of(state)) == std::end(immune);
}

u64 blast_positions(const Dimension& w, double x, double y, double z, float radius, std::span<const float, kBlastRays> strengths,
                    BlastScratch& scratch, std::vector<BlockAt>& out, BlastRule rule, std::span<const u64> immune) {
    constexpr float kStep = 0.3f, kLoss = 0.22500001f;
    constexpr double kStepD = 0.30000001192092896;  // (double) 0.3f
    constexpr double kHorizontalLimit = 3.0e7;      // Level.isInWorldBoundsHorizontal
    out.clear();
    if (!(radius > 0.0f)) return 0;  // (no ray gets anywhere - a creeper's radius is what its tag says -, and there is no cube)
    // What the rays take is a set (a HashSet<BlockPos> in vanilla): here a bit per block of the
    // cube a ray can reach - it loses 0.225 of at most 1.3 radii every 0.3 blocks -, as much of it
    // as is inside the world. Next to it, what each of those blocks resists with, looked up when a
    // ray first comes by: the rays pass some 25 000 points, three to a block and many rays through
    // the same block near the centre. Asking the world at every point instead costs 227 us for a TNT
    // on flat ground, this 175 (bench "blast", release, i5-9300H).
    // (Only a tag asks for more than a few blocks: a charged creeper's radius may be 254, whose cube is 300 million blocks,
    // and that of a cart of TNT a thousand and more. Beyond kMostKept the world is asked at every point, and what the rays
    // took is a list of theirs, sorted: as long as the rays are, not as large as the cube.)
    constexpr usize kMostKept = usize{1} << 21;
    const i32 reach = static_cast<i32>(radius * 1.3f / kLoss * kStep) + 2;
    const i32 cx = floor_i(x) - reach, cy = std::max(floor_i(y) - reach, w.min_y()), cz = floor_i(z) - reach;
    const i32 top = std::min(floor_i(y) + reach, w.max_y());
    if (top < cy) return 0;  // (it is so far above or below the world that no ray begins in it)
    const usize side = 2 * static_cast<usize>(reach) + 1, high = static_cast<usize>(top - cy) + 1, cells = side * high * side;
    // Air: Optional.empty(). And what a blast that spares rails leaves where it is: air under a rail, and a block, which wears a
    // ray down as if it resisted by nought.
    constexpr float kUnknown = -2.0f, kNoResistance = -1.0f, kSparedAir = -3.0f, kSpared = -4.0f;
    std::vector<usize> far;
    u64 points = 0;
    const auto left_alone = [&](BlockState state, i32 bx, i32 by, i32 bz) {
        return rail::is_rail(state) || rail::is_rail(w.block(bx, by + 1, bz));
    };
    const auto trace = [&](auto keeps) {
        constexpr bool kept = decltype(keeps)::value;
        u32 ray = 0;
        for (i32 xx = 0; xx < 16; ++xx) {
            for (i32 yy = 0; yy < 16; ++yy) {
                for (i32 zz = 0; zz < 16; ++zz) {
                    if (xx != 0 && xx != 15 && yy != 0 && yy != 15 && zz != 0 && zz != 15) continue;
                    double xd = static_cast<double>(static_cast<float>(xx) / 15.0f * 2.0f - 1.0f);
                    double yd = static_cast<double>(static_cast<float>(yy) / 15.0f * 2.0f - 1.0f);
                    double zd = static_cast<double>(static_cast<float>(zz) / 15.0f * 2.0f - 1.0f);
                    const double d = std::sqrt(xd * xd + yd * yd + zd * zd);
                    xd /= d, yd /= d, zd /= d;
                    float power = radius * (0.7f + strengths[ray++] * 0.6f);
                    double xp = x, yp = y, zp = z;
                    for (; power > 0; power -= kLoss, ++points) {
                        const i32 bx = floor_i(xp), by = floor_i(yp), bz = floor_i(zp);
                        // Level.isInWorldBounds
                        if (by < w.min_y() || by > w.max_y() || std::fabs(static_cast<double>(bx)) >= kHorizontalLimit ||
                            std::fabs(static_cast<double>(bz)) >= kHorizontalLimit)
                            break;
                        const usize cell = (static_cast<usize>(bx - cx) * high + static_cast<usize>(by - cy)) * side +
                                           static_cast<usize>(bz - cz);
                        DCHECK(cell < cells);
                        // ExplosionDamageCalculator.getBlockExplosionResistance: air does not resist; a
                        // block resists as itself or as the fluid in it, whichever is more (a slab in
                        // water as water does). A fluid's resistance is its block's: mcgen checks.
                        float resistance = kUnknown;
                        if constexpr (kept) resistance = scratch.resistance[cell];
                        if (resistance == kUnknown) {
                            const BlockState state = w.block(bx, by, bz);
                            resistance =
                                state == kAir || is_air(state) ? kNoResistance : block_info_of(state).explosion_resistance;
                            // "block.is(immuneBlocks) ? Optional.of(3600000.0f) : Optional.empty()"
                            if (rule == BlastRule::kWind)
                                resistance = (block_info_of(state).flags & block_flag::kWindProof) ? 3600000.0f : kNoResistance;
                            else if (UNLIKELY(rule == BlastRule::kListed))
                                resistance = block_of(state) >> 6 < immune.size() &&
                                                     (immune[block_of(state) >> 6] >> (block_of(state) & 63) & 1)
                                                 ? 3600000.0f
                                                 : kNoResistance;
                            else if (flags_of(state) & state::kHasFluid)
                                resistance = std::max(
                                    resistance,
                                    block_info_of(static_cast<BlockState>(state::fluid_legacy_of(state))).explosion_resistance);
                            if (UNLIKELY(rule == BlastRule::kBlueSkull) && resistance > 0.8f && wither_breaks(state))
                                resistance = 0.8f;
                            if (UNLIKELY(rule == BlastRule::kSparesRails) && left_alone(state, bx, by, bz))
                                resistance = resistance < 0 ? kSparedAir : kSpared;
                            else if (UNLIKELY(rule == BlastRule::kSparesPortals) &&
                                     block_of(state) == block_of(static_cast<BlockState>(proto::gen::block::kNetherPortal)))
                                resistance = kSparedAir;  // ("Optional.empty()", as air's)
                            if constexpr (kept) scratch.resistance[cell] = resistance;
                        }
                        if (resistance >= 0)
                            power -= (resistance + kStep) * kStep;
                        else if (UNLIKELY(resistance == kSpared))
                            power -= (0.0f + kStep) * kStep;
                        if (power > 0 && LIKELY(resistance >= kNoResistance)) {  // air too: it counts in the packet
                            if constexpr (kept)
                                scratch.reached[cell >> 6] |= 1ull << (cell & 63);
                            else if (far.empty() || far.back() != cell)
                                far.push_back(cell);
                        }
                        xp += xd * kStepD;
                        yp += yd * kStepD;
                        zp += zd * kStepD;
                    }
                }
            }
        }
    };
    if (LIKELY(cells <= kMostKept)) {
        scratch.resistance.assign(cells, kUnknown);
        scratch.reached.assign((cells + 63) / 64, 0);
        trace(std::true_type{});
    } else {
        trace(std::false_type{});
        std::sort(far.begin(), far.end());
        far.erase(std::unique(far.begin(), far.end()), far.end());
        out.reserve(far.size());
        for (const usize cell : far) {
            const usize row = cell / side;
            out.push_back(
                {cx + static_cast<i32>(row / high), cy + static_cast<i32>(row % high), cz + static_cast<i32>(cell % side)});
        }
        return points;
    }
    for (usize word = 0; word < scratch.reached.size(); ++word) {
        for (u64 bits = scratch.reached[word]; bits; bits &= bits - 1) {
            const u32 bit = static_cast<u32>(word) * 64 + static_cast<u32>(std::countr_zero(bits));
            const u32 row = bit / static_cast<u32>(side);  // (a division of 32 bits: of 64 it takes twice as long, or more)
            out.push_back({cx + static_cast<i32>(row / static_cast<u32>(high)),
                           cy + static_cast<i32>(row % static_cast<u32>(high)),
                           cz + static_cast<i32>(bit % static_cast<u32>(side))});
        }
    }
    return points;
}

}  // namespace world
