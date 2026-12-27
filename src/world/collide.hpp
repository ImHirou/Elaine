// SPDX-License-Identifier: GPL-3.0-or-later
// Boxes against the blocks of a dimension: how far something can move, what it stands on, and
// whether a line between two points is free.
//
// Ports of vanilla (26.3), each read from the jar:
//   BlockCollisions (which block shapes a box meets, in which order)   ->  all of the below
//   Shapes.joinIsNotEmpty, IndexMerger (does a shape overlap a box)    ->  the same
//   Shapes.collide / VoxelShape.collideX                               ->  collide()
//   Entity.collide, collectCandidateStepUpHeights (stepping up)        ->  collide()
//   CollisionGetter.noCollision                                        ->  no_collision()
//   CollisionGetter.findSupportingBlock                                ->  supporting_block()
//   EntityType.getYOffset (where a spawn egg's mob stands)             ->  spawn_offset()
//   BlockGetter.clip with ClipContext.Block.COLLIDER / FALLDAMAGE_RESETTING  ->  clip_hits*()
//   ServerExplosion.calculateExplodedPositions                         ->  blast_positions()
//
// A collision shape is what it is in vanilla - a grid of cells (gen::physics::kShapes), not a
// list of boxes - because the grid is observable: an entity is stopped by the cells in front of
// it, one cell at a time, and may step up to any of the grid's heights. The 1e-7 margins, the
// order of the comparisons and the order in which shapes are visited are vanilla's; movement
// that comes out of here is the movement vanilla computes, bit for bit (tests/unit/physics_test.cpp
// replays recordings of a vanilla server).
//
// Two implementations of everything: the one the server runs, with shortcuts for what nearly
// every block is (air, a full cube, one box), and `slow::` - vanilla's algorithms written out
// the long way, cell by cell. The unit tests hold the two against each other.
//
// The world border (world/border.hpp) is a wall to who asks for himself, and only near it: its wall is one more shape of a
// move (`source`), and border_meets() what Level.noCollision asks of it.
//
// Who is a wall itself (Entity.canBeCollidedWith: a shulker, a boat) is known to the game
// alone, and is handed in as a box (`walls`). The shapes that depend on
// who asks are: powder snow's and scaffolding's (`Who`). The ones that are a block entity's - what a piston is
// moving, a shulker box with its lid up - are asked of the dimension (Dimension::moving_shape), box by box.
#pragma once

#include <array>
#include <limits>

#include <span>
#include <vector>

#include "world/dimension.hpp"

namespace world {

struct Aabb {
    double min[3], max[3];
    bool operator==(const Aabb&) const = default;
};

// EntityDimensions.makeBoundingBox: the box of something `width` wide and `height` tall at (x, y, z).
ALWAYS_INLINE Aabb entity_box(double x, double y, double z, float width, float height) {
    const double w = static_cast<double>(width / 2.0f), h = static_cast<double>(height);
    return {{x - w, y, z - w}, {x + w, y + h, z + w}};
}
// AABB.expandTowards
ALWAYS_INLINE Aabb expand_towards(Aabb b, double dx, double dy, double dz) {
    if (dx < 0)
        b.min[0] += dx;
    else if (dx > 0)
        b.max[0] += dx;
    if (dy < 0)
        b.min[1] += dy;
    else if (dy > 0)
        b.max[1] += dy;
    if (dz < 0)
        b.min[2] += dz;
    else if (dz > 0)
        b.max[2] += dz;
    return b;
}
// AABB.move
ALWAYS_INLINE Aabb moved(const Aabb& b, double dx, double dy, double dz) {
    return {{b.min[0] + dx, b.min[1] + dy, b.min[2] + dz}, {b.max[0] + dx, b.max[1] + dy, b.max[2] + dz}};
}
// AABB.inflate (deflate is inflate by the negative)
ALWAYS_INLINE Aabb inflated(const Aabb& b, double dx, double dy, double dz) {
    return {{b.min[0] - dx, b.min[1] - dy, b.min[2] - dz}, {b.max[0] + dx, b.max[1] + dy, b.max[2] + dz}};
}
// AABB.intersects: touching is not intersecting.
ALWAYS_INLINE bool intersects(const Aabb& a, const Aabb& b) {
    return a.min[0] < b.max[0] && a.max[0] > b.min[0] && a.min[1] < b.max[1] && a.max[1] > b.min[1] && a.min[2] < b.max[2] &&
           a.max[2] > b.min[2];
}

// AABB.clip(from, to), as far as whether and where: the first point at which the way from `from` to `to` enters
// the box - by a face it comes at from outside (AABB.getDirection / clipPoint, with their 1e-7). One that begins
// inside enters nowhere.
inline bool clip_box(const Aabb& box, const double from[3], const double to[3], double at[3]) {
    double best = 1.0;
    bool found = false;
    for (u32 a = 0; a < 3; ++a) {
        const double d = to[a] - from[a];
        if (!(d > 1.0E-7 || d < -1.0E-7)) continue;
        const double scale = ((d > 0 ? box.min[a] : box.max[a]) - from[a]) / d;
        const u32 b = (a + 1) % 3, c = (a + 2) % 3;
        const double pb = from[b] + scale * (to[b] - from[b]), pc = from[c] + scale * (to[c] - from[c]);
        if (0.0 < scale && scale < best && box.min[b] - 1.0E-7 < pb && pb < box.max[b] + 1.0E-7 && box.min[c] - 1.0E-7 < pc &&
            pc < box.max[c] + 1.0E-7) {
            best = scale;
            found = true;
        }
    }
    if (found)
        for (u32 a = 0; a < 3; ++a) at[a] = from[a] + best * (to[a] - from[a]);
    return found;
}

// One collision shape a box meets, moved to its block (VoxelShape.move).
struct Collider {
    Aabb box;  // a shape of one cell: that cell. A grid: the block's own cube (its coordinates are in the shape)
    i32 x, y, z;
    u16 shape;                              // 0 for a shape of one cell, else its index in gen::physics::kShapes - or...
    static constexpr u16 kBorder = 0xFFFF;  // ...the world border: everything but `box`
};
struct CollideScratch {  // reused between calls: no allocation once it has grown
    std::vector<Collider> colliders, step_colliders;
};

// CollisionContext.of(entity), as far as a block here asks who it is: powder snow, which is nothing
// to most (PowderSnowBlock.getCollisionShape) - but to what has fallen more than two and a half
// blocks the lower nine tenths of a block (kSnowFalling), and a whole block to a falling block
// (kSnowFull) and to what walks on it - a rabbit, what wears leather boots - while its feet are
// above the block and it is not sneaking (kSnowAbove: `bottom` is EntityCollisionContext's
// entityBottom, its y as the query began). Nobody in particular - a block being placed, a mob an
// egg puts down - is kSnowNone.
struct Who {
    enum : u8 { kSnowNone, kSnowFalling, kSnowFull, kSnowAbove };
    u8 snow = kSnowNone;
    double bottom = 0;
    // ...and scaffolding, which is its whole shape to nobody in particular and to who is above it, the floor of
    // a piece that hangs to who is in it, and else nothing (ScaffoldingBlock.getCollisionShape): `somebody` is
    // an entity, whose `bottom` then is its y whatever it is to snow.
    bool somebody = false;
    bool sneaks = false;  // isDescending(): it goes down through what it could stand on, of either
    // ...and lava, which is nothing to anybody but a strider: a source of it with no lava over it is half a block to one whose
    // feet are above that (LiquidBlock.getCollisionShape; LivingEntity.canStandOnFluid, getLiquidCollisionShape).
    bool lava = false;
    // CollisionContext.isPlacement, as withPosition makes one: powder snow and scaffolding are nothing to it, whoever asks.
    bool placing = false;
    bool operator==(const Who&) const = default;
};

// `near`, in the three queries below: what the caller knows the sections around the box to hold
// (Dimension::holds over cells that include every cell the query reads - one block further
// than its box on every side), or kAskSections to have the query ask for itself. Whoever asks
// several things about one place asks the sections once: that is a chunk lookup and a cache
// line of the chunk each time, more than the rest of a query that then finds only air.
inline constexpr u32 kAskSections = ~0u;

// Entity.collide: the part of `move` the blocks leave to something whose box is `box`. Axis by
// axis in Direction.axisStepOrder - y first, then the longer of x and z - and, for what can
// step (`max_up_step`: Entity.maxUpStep(); `on_ground`: Entity.onGround() as the move begins),
// up onto what is in the way. `walls`: the boxes of who is one (Level.getEntityCollisions), asked for where the whole of the
// move and the step reach: they are in the way as a block is, and are looked at before any. `source`: where who moves is
// (its x, y and z), of whom the world border may be near - it is in the way behind the walls and before the blocks, if it is as
// near as collectCollidersIgnoringWorldBorder asks (which looks at it all the same: isInsideCloseToBorder). Null: it is far.
void collide(const Dimension& w, const Aabb& box, const double move[3], float max_up_step, bool on_ground, double out[3],
             CollideScratch& scratch, u32 near = kAskSections, Who who = {}, std::span<const Aabb> walls = {},
             const double* source = nullptr);

// "!noBorderCollision(source, box)", of a source at (x, z): is the world border near enough to it to be a wall, and does that
// wall reach into the box?
bool border_meets(const Border& border, double x, double z, const Aabb& box);

// CollisionGetter.noBlockCollision(entity, box): does no block's collision shape overlap `box`? (Level.noCollision, which asks
// for walls that live as well, is Game::no_collision.)
bool no_collision(const Dimension& w, const Aabb& box, u32 near = kAskSections, Who who = {});

// ServerGamePacketListenerImpl.isEntityCollidingWithAnythingNew, of the blocks: does the shape of one overlap `box`, and `old`
// nowhere? (`who`: CollisionContext.withPosition(entity, where it was), so one that is `placing`.)
bool collides_anew(const Dimension& w, const Aabb& box, const Aabb& old, u32 near = kAskSections, Who who = {});
// ...and of one shape of a single cell - who is a wall himself: "Shapes.joinIsNotEmpty(shape, oldShape, BooleanOp.AND)".
bool boxes_join(const Aabb& shape, const Aabb& box);

// BlockState.getCollisionShape(level, pos) of the block that stands there, to nobody in particular, as VoxelShape.min and max of
// Axis.Y have it: from the block's own floor. Of nothing: infinity and minus infinity (VoxelShape.isEmpty). A cold path's.
struct Reach {
    double low = std::numeric_limits<double>::infinity(), high = -std::numeric_limits<double>::infinity();
};
Reach collision_reach(const Dimension& w, i32 x, i32 y, i32 z);

// CollisionGetter.getBlockCollisions(entity, box), each shape as its boxes (VoxelShape.toAabbs, but a box for every
// full cell: unmerged - for who takes their union, which is the same). Appended to `out`. A cold path's: where a
// free place is looked for (CollisionGetter.findFreePosition).
// `within`: of the shapes that are whole within the world border alone.
void block_collision_boxes(const Dimension& w, const Aabb& box, std::vector<Aabb>& out, Who who = {}, bool within = false);

// Level.findSupportingBlock(entity, box): of the blocks whose collision shape `box` overlaps,
// the one whose centre is nearest to (x, y, z); of several as near, the one that
// Vec3i.compareTo puts last (y, then z, then x). False if there is none.
bool supporting_block(const Dimension& w, const Aabb& box, double x, double y, double z, i32 out[3], u32 near = kAskSections,
                      Who who = {});

// "Shapes.joinIsNotEmpty(state.getCollisionShape(level, pos).move(pos), Shapes.create(box), BooleanOp.AND)": does the collision
// shape that the block at (x, y, z) has for nobody in particular - and that block's alone - reach into `box`? What a boat asks
// of each block about it (phys::boat_ground_friction).
bool block_meets(const Dimension& w, BlockState s, i32 x, i32 y, i32 z, const Aabb& box);

// BlockGetter.clip(new ClipContext(from, to, Block.OUTLINE, fluid, nobody in particular)): what a
// look from `from` to `to` is stopped by - the outline of a block, or a fluid of the kind that
// is asked for, whichever is nearer (the block, of two as near). Where vanilla's answer hangs on
// the past - the shape of a fluid state is the one it was first asked for with,
// FlowingFluid.getShape - the fluid is as high as it stands in that cell.
enum class ClipFluid : u8 { kNone, kSourceOnly, kAny, kWater };  // ClipContext.Fluid
enum class ClipBlock : u8 { kOutline, kCollider, kVisual };      // ClipContext.Block: the shape a block has for the look
// BlockState.getCollisionShape(level, pos), as boxes in block coordinates: moved by where it stands (collision_boxes_at) - or,
// of what a piston is moving and a shulker box whose lid is not down, what its block entity says just now, in `own`.
using NowBoxes = std::array<Box, Dimension::kMovingBoxes>;
std::span<const Box> collision_boxes_now(const Dimension& w, BlockState s, i32 x, i32 y, i32 z, NowBoxes& own);
struct ClipHit {
    bool hit = false;     // HitResult.Type.BLOCK, not MISS
    bool inside = false;  // the look began in the shape
    u8 face = 0;          // BlockHitResult.getDirection: the side that was met
    i32 x = 0, y = 0, z = 0;
    double at[3] = {0, 0, 0};  // getLocation
    bool border =
        false;  // isWorldBorderHit: what was hit is the world border, and x, y, z is where that is, no block that was met
};
ClipHit clip(const Dimension& w, const double from[3], const double to[3], ClipBlock block, ClipFluid fluid);
// CollisionGetter.clipIncludingBorder, by the shapes that stop a body and through any fluid - what flies looks so along its way,
// and what is aimed as if it flew (ProjectileUtil): a look that begins within the world border and ends outside of it ends at
// that instead, on no block (ClipHit::border).
ClipHit clip_to_border(const Dimension& w, const double from[3], const double to[3]);
// How far clip() looks along a line, in the blocks it goes through. (Vanilla looks to its end.) A look is 128 blocks at the
// most; what a player throws, and the reach of its spear, are longer by the step it has just taken, and a step is what
// a client says it was: a few blocks, 3,200 with movement_speed at its most (1024) - or sixty million, of one that says it
// came from the other end of the world.
inline constexpr u32 kFarthestLook = 1u << 14;
inline ClipHit clip_outline(const Dimension& w, const double from[3], const double to[3], ClipFluid fluid) {
    return clip(w, from, to, ClipBlock::kOutline, fluid);
}
// EntityType.getYOffset: how far above the bottom of block (x, y, z) something whose box is `box`
// (set at the block's middle, one block up: x + 0.5, y + 1, z + 0.5) comes to rest - on what
// stands in that block or, `moved_up` (it was put on top of the block that was clicked), in the
// one below; it falls one block at most, two when moved up. Only the shapes of that column
// count (Level.getCollisions(null, its cells)) - and the `walls` in it -, however wide the box. What a spawn egg's mob
// stands on when it appears.
double spawn_offset(const Dimension& w, i32 x, i32 y, i32 z, bool moved_up, const Aabb& box, CollideScratch& scratch,
                    std::span<const Aabb> walls = {});

// BlockGetter.clip(new ClipContext(from, to, COLLIDER, Fluid.NONE)).getType() != MISS: does the
// line from `from` to `to` meet the collision shape of a block?
bool clip_hits(const Dimension& w, const double from[3], const double to[3]);
// The same with ClipContext.Block.FALLDAMAGE_RESETTING and Fluid.WATER: a block in
// #fall_damage_resetting (cobweb, what can be climbed) counts as a full cube, water as the part
// of its cell it fills, everything else as nothing. Of a player portals count too, each as a full cube: the end's and its
// gateways, and - where the game rule players_nether_portal_default_delay is nought - the nether's.
enum class FallsThrough : u8 { kPortals, kNetherPortals, kNone };  // what does not break it
bool clip_hits_fall_resetting(const Dimension& w, const double from[3], const double to[3],
                              FallsThrough portals = FallsThrough::kPortals);

// The same answers the long way round (see top). For tests and for nothing else.
namespace slow {
void collide(const Dimension& w, const Aabb& box, const double move[3], float max_up_step, bool on_ground, double out[3],
             std::span<const Aabb> walls = {}, const double* source = nullptr);
bool no_collision(const Dimension& w, const Aabb& box);
bool supporting_block(const Dimension& w, const Aabb& box, double x, double y, double z, i32 out[3]);
double spawn_offset(const Dimension& w, i32 x, i32 y, i32 z, bool moved_up, const Aabb& box);
}  // namespace slow

// ServerExplosion.calculateExplodedPositions: the blocks an explosion of `radius` at (x, y, z)
// reaches - 1352 rays from the centre through the faces of a 16^3 cube, each with a strength of
// radius * (0.7 + 0.6 * strengths[i]) that every block on its way wears down by its explosion
// resistance. `strengths` are the rays' draws of RandomSource.nextFloat(), in order. `out` gets
// each position once, air included (vanilla counts it), in no order that means anything.
inline constexpr u32 kBlastRays = 16 * 16 * 16 - 14 * 14 * 14;
struct BlastScratch {               // reused between explosions
    std::vector<u64> reached;       // a bit per block of the cube the rays can get to, inside the world
    std::vector<float> resistance;  // what each of those blocks resists with, once looked up (of a blast of no absurd size)
};
struct BlockAt {
    i32 x, y, z;
};
enum class BlastRule : u8 {
    kPlain,  // every block resists as it does
    // SimpleExplosionDamageCalculator with its immune blocks, a burst of wind's - nothing resists but what is in
    // #blocks_wind_charge_explosions, which no ray gets past.
    kWind,
    // MinecartTNT.getBlockExplosionResistance, shouldBlockExplode, of one that is primed: a rail and what lies under one resist
    // nothing, and stay.
    kSparesRails,
    // PrimedTnt.USED_PORTAL_DAMAGE_CALCULATOR, of what blows up soon after it came through a portal: a nether portal resists
    // nothing, and stays.
    kSparesPortals,
    // WitherSkull.getBlockExplosionResistance, of a blue one: "isDangerous() && WitherBoss.canDestroy(block) ? Math.min(0.8f,
    // resistance) : resistance".
    kBlueSkull,
    // SimpleExplosionDamageCalculator with immune blocks of a data pack's (`immune`, a bit a block): as kWind.
    kListed,
};
bool wither_breaks(BlockState state);  // WitherBoss.canDestroy
// How many points the rays have looked at, three to a block: what it costs.
u64 blast_positions(const Dimension& w, double x, double y, double z, float radius, std::span<const float, kBlastRays> strengths,
                    BlastScratch& scratch, std::vector<BlockAt>& out, BlastRule rule = BlastRule::kPlain,
                    std::span<const u64> immune = {});

}  // namespace world
