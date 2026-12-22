// SPDX-License-Identifier: GPL-3.0-or-later
// Cushions: a cushion lies on what is below it (BlockAttachedEntity), wherever on that it was put. From the 26.3 jar:
// CushionItem.useOn, Cushion (canBePlacedAt, wouldSurviveAt and what they ask, tickAtCheckInterval, destroyIfInFire, hurtServer,
// dropItem, showBreakingParticles, getPickResult).
//
// It is one of those that hang (server/entities/hanging.cpp: Game::hung_) with no face: its box is that of its type where it
// stands, and it has no direction. Its colour is in the column a painting's picture is in (entity::Store::set_cushion).
//
// Lightning breaks one (Game::struck_by_lightning), and what falls of it is not hurt for a second: Game::spare_item.
//
// What is NOT here: sitting on one (interact: "player.startRiding(this)") - nothing rides anything here yet -, so the sounds of
// that, and a hand on one does nothing.
#include <algorithm>
#include <cmath>
#include <limits>

#include "item/codec.hpp"
#include "phys/physics.hpp"
#include "server/game.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;

namespace {

double next_up(double v) { return std::nextafter(v, std::numeric_limits<double>::infinity()); }
double next_down(double v) { return std::nextafter(v, -std::numeric_limits<double>::infinity()); }

// AABB.nextDeflated
world::Aabb next_deflated(world::Aabb b) {
    for (u32 a = 0; a < 3; ++a) b.min[a] = next_up(b.min[a]), b.max[a] = next_down(b.max[a]);
    return b;
}

// Every block that a box is in (BlockPos.betweenClosed, BlockFinder), until `see` says so. False: it never did.
template <class F>
bool any_block(const world::Aabb& b, F&& see) {
    const i32 lo[3] = {floor_int(b.min[0]), floor_int(b.min[1]), floor_int(b.min[2])};
    const i32 hi[3] = {floor_int(b.max[0]), floor_int(b.max[1]), floor_int(b.max[2])};
    for (i32 z = lo[2]; z <= hi[2]; ++z)
        for (i32 y = lo[1]; y <= hi[1]; ++y)
            for (i32 x = lo[0]; x <= hi[0]; ++x)
                if (see(BlockPos{x, y, z})) return true;
    return false;
}

// #cushion_uses_collision_shape: what is hollow. Where one was clicked is asked of what stops a body in it, not of its outline.
bool is_hollow(BlockState s) {
    namespace b = gen::block;
    const u32 block = world::block_of(s);
    return std::ranges::any_of(std::initializer_list<u32>{b::kCauldron, b::kWaterCauldron, b::kLavaCauldron,
                                                          b::kPowderSnowCauldron, b::kHopper, b::kComposter},
                               [&](u32 state) { return world::block_of(static_cast<BlockState>(state)) == block; });
}

// BlockGetter.clip's AABB.clip(boxes, from, to, pos): the first of the boxes' faces on the way, and where; false: none is.
bool clip_boxes(std::span<const world::Box> boxes, BlockPos pos, const double from[3], const double to[3], double at[3],
                u32& face) {
    constexpr double kEpsilon = 1.0E-7;
    static constexpr u8 kFace[3][2] = {{world::kWest, world::kEast}, {world::kDown, world::kUp}, {world::kNorth, world::kSouth}};
    const double corner[3] = {static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z)};
    double d[3], scale = 1.0;
    for (u32 a = 0; a < 3; ++a) d[a] = to[a] - from[a];
    bool hit = false;
    for (const world::Box& box : boxes)
        for (u32 a = 0; a < 3; ++a) {
            if (!(d[a] > kEpsilon) && !(d[a] < -kEpsilon)) continue;
            const bool back = d[a] < 0.0;
            const double s = (corner[a] + (back ? box.max[a] : box.min[a]) - from[a]) / d[a];
            if (!(0.0 < s) || !(s < scale)) continue;
            bool in = true;
            for (const u32 o : {(a + 1) % 3, (a + 2) % 3}) {
                const double p = from[o] + s * d[o];
                in &= corner[o] + box.min[o] - kEpsilon < p && p < corner[o] + box.max[o] + kEpsilon;
            }
            if (in) scale = s, face = kFace[a][back], hit = true;
        }
    for (u32 a = 0; a < 3; ++a) at[a] = from[a] + scale * d[a];
    return hit;
}

world::Aabb cushion_box(const double at[3]) {
    const entity_type::Info& info = entity_type::kInfo[entity_type::kCushion];
    return world::entity_box(at[0], at[1], at[2], info.width, info.height);
}

}  // namespace

// Cushion.wouldSurviveAt: the outline of something is right below it, and it is not wholly inside of what suffocates.
bool Game::cushion_stays(const world::Aabb& box) const {
    // hasAnchorBelow: a sixty-fourth of a block; of a block that is lower than its cell the one below is looked at as well
    world::Aabb anchor = box;
    anchor.min[1] = box.min[1] - 0.015625, anchor.max[1] = box.min[1];
    anchor.max[0] = next_down(box.max[0]), anchor.max[2] = next_down(box.max[2]);
    world::Aabb near = anchor;
    near.min[1] -= 0.125;
    const bool held = any_block(near, [&](BlockPos p) {
        const BlockState s = world_.block(p.x, p.y, p.z);
        const std::span<const world::Box> outline = world::outline_boxes(s);
        if (outline.empty()) return false;
        double off[3] = {0.0, 0.0, 0.0};
        world::outline_offset(s, p.x, p.z, off);
        const double corner[3] = {static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)};
        world::Aabb bounds;
        for (u32 a = 0; a < 3; ++a) {
            double lo = outline[0].min[a], hi = outline[0].max[a];
            for (const world::Box& b : outline) lo = std::min(lo, b.min[a]), hi = std::max(hi, b.max[a]);
            bounds.min[a] = corner[a] + (lo + off[a]), bounds.max[a] = corner[a] + (hi + off[a]);
        }
        return world::intersects(bounds, anchor);
    });
    // isCoveredBySuffocatingBlocks
    return held && any_block(next_deflated(box), [&](BlockPos p) { return !gen::physics::suffocating(state_for_client(p)); });
}

// Cushion.isAnchorBuried: is all of the slice it would rest on inside of blocks?
bool Game::cushion_buried(const world::Aabb& box) const {
    world::Aabb slice = box;
    slice.max[1] = box.min[1] + 0.015625;
    slice = next_deflated(slice);
    std::vector<world::Aabb> in;
    world::block_collision_boxes(world_, slice, in);
    // (What of the slice no box is in: looked for in the cells that the sides of the boxes cut it into.)
    std::vector<double> cuts[3];
    for (u32 a = 0; a < 3; ++a) {
        cuts[a] = {slice.min[a], slice.max[a]};
        for (const world::Aabb& b : in)
            for (const double v : {b.min[a], b.max[a]})
                if (v > slice.min[a] && v < slice.max[a]) cuts[a].push_back(v);
        std::sort(cuts[a].begin(), cuts[a].end());
    }
    for (usize i = 0; i + 1 < cuts[0].size(); ++i)
        for (usize j = 0; j + 1 < cuts[1].size(); ++j)
            for (usize k = 0; k + 1 < cuts[2].size(); ++k) {
                const double c[3] = {(cuts[0][i] + cuts[0][i + 1]) / 2.0, (cuts[1][j] + cuts[1][j + 1]) / 2.0,
                                     (cuts[2][k] + cuts[2][k + 1]) / 2.0};
                if (std::none_of(in.begin(), in.end(), [&](const world::Aabb& b) {
                        return b.min[0] <= c[0] && c[0] <= b.max[0] && b.min[1] <= c[1] && c[1] <= b.max[1] && b.min[2] <= c[2] &&
                               c[2] <= b.max[2];
                    }))
                    return false;
            }
    return true;
}

// CushionItem.useOn: onto the top of what was clicked, there where it is - in the middle of the block, at the height that was
// clicked -, looking the way who puts it there does, by quarters of a turn.
Game::Used Game::place_cushion(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const BlockState clicked = world_.block(u.pos.x, u.pos.y, u.pos.z);
    u32 face = u.direction;
    double at[3] = {static_cast<double>(u.pos.x) + static_cast<double>(u.cursor_x),
                    static_cast<double>(u.pos.y) + static_cast<double>(u.cursor_y),
                    static_cast<double>(u.pos.z) + static_cast<double>(u.cursor_z)};
    if (is_hollow(clicked)) {
        // recalculateContextForSpecialCollisionShapes: the look goes on by a thousandth of a block, against what stops a body
        const double eyes[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
        double ray[3], to[3], hit[3];
        for (u32 a = 0; a < 3; ++a) ray[a] = at[a] - eyes[a];
        const double length = std::sqrt(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2]);
        for (u32 a = 0; a < 3; ++a) to[a] = at[a] + (length < 1.0E-5 ? 0.0 : ray[a] / length * 0.001);
        bool dynamic = false;
        if (clip_boxes(world::collision_boxes(clicked, dynamic), u.pos, eyes, to, hit, face)) std::copy(hit, hit + 3, at);
    }
    // (A click may say that it was at no number, which passes for one on the block: at that height nothing holds a cushion.)
    if (face != world::kUp || !std::isfinite(at[1])) return Used::kFail;
    BlockPos pos = u.pos;  // BlockPlaceContext.getClickedPos
    if (!can_be_replaced(pi, clicked, held, u, true)) pos.y += 1;
    const double stands[3] = {static_cast<double>(pos.x) + 0.5, at[1], static_cast<double>(pos.z) + 0.5};
    const world::Aabb box = cushion_box(stands);
    if (!cushion_stays(box) || cushion_buried(box)) return Used::kFail;
    entities_in(box, item_scratch_);
    for (const u32 row : item_scratch_)
        if (ents_.type[row] == entity_type::kCushion) return Used::kFail;
    if (!may_use(pi, held) || ents_.full()) return Used::kFail;

    const u32 slot = make_cushion(stands);
    u32 row = ents_.by_slot(slot);
    if (const item::Patches::Found said = item::effective(held, item::component::kCushionColor);
        said.state == item::Patches::State::kSet && !said.value.empty()) {
        Reader r(said.value);
        if (const u32 color = r.varint(); r.ok && color < 16) ents_.set_cushion(row, color);
    }
    name_after_stack(row, held);
    // "updateCustomEntityTag", then "snapTo(entityPos, ...)": whatever its tag says of where
    const EggType data = egg_type(held);
    if (data.ok && data.type == entity_type::kCushion && !data.rest.empty()) {
        nbt::Doc doc;
        std::string why;
        if (doc.parse(data.rest, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound ||
            !load_over(slot, doc.root(), why)) {
            remove_entity(slot);
            return Used::kFail;
        }
        row = ents_.by_slot(slot);
        put_cushion(slot, stands);
    }
    const u32 quarter = static_cast<u32>(floor_int(static_cast<double>(ents_.yaw[pi]) / 90.0 + 0.5)) & 3;  // Direction.fromYRot
    ents_.yaw[row] = static_cast<float>(quarter * 90), ents_.pitch[row] = 0.0f;
    tracker_.created_as_it_is(row);
    burn_cushion(slot);
    play_sound(gen::sound::kEntityCushionPlace, cb::Sound::kSourceBlocks, stands[0], stands[1], stands[2], 0.75f, 0.8f);
    game_event(events::kEntityPlace, stands[0], stands[1], stands[2], pi);
    consume(pi, u.hand);
    return Used::kSuccess;
}

// A new one, which stands there: white, turned to the south.
u32 Game::make_cushion(const double at[3]) {
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    entity::Store::Moves moved;
    const u32 slot = ents_.slot[tracker_.spawn(entity_type::kCushion, false, uuid, at[0], at[1], at[2], 0.0f, 0.0f, moved)];
    hang(slot, {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])}, 0);
    return slot;
}

// Cushion.setPos: it stands there, and is in the block that holds the place.
void Game::put_cushion(u32 slot, const double at[3]) {
    const u32 row = ents_.by_slot(slot);
    Hung& h = hung_[hung_of_slot_[slot]];
    ents_.x[row] = at[0], ents_.y[row] = at[1], ents_.z[row] = at[2];
    h.pos = {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
    h.box = cushion_box(at);
    move_in_still_grid(slot, at[0], at[2]);
    ents_.flags[row] |= entity::flag::kNeedsSync;
}

// Cushion.destroyIfInFire: a block of fire it is in burns it. True: it is gone.
bool Game::burn_cushion(u32 slot) {
    const world::Aabb box = next_deflated(hung_[hung_of_slot_[slot]].box);
    if (!any_block(box, [&](BlockPos p) {
            const u32 kind = world::block_info_of(world_.block(p.x, p.y, p.z)).kind;
            return kind == gen::block_kind::kFire || kind == gen::block_kind::kSoulFire;  // BlockTags.FIRE
        }))
        return false;
    hurt(ents_.by_slot(slot), entity::damage_of(dmg::kInFire), 1.0f);
    return slot >= hung_of_slot_.size() || hung_of_slot_[slot] == kNone;
}

// tickAtCheckInterval, before it is asked whether it stays: the fluid it stands in - of which lava takes it
// (InsideBlockEffectType. LAVA_IGNITE, lavaHurt) - and fire. True: it is gone.
bool Game::check_cushion(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    const double y = ents_.y[row];
    const BlockPos at{floor_int(ents_.x[row]), floor_int(y), floor_int(ents_.z[row])};
    const world::FluidState fluid = world::fluid_of(world_.block(at.x, at.y, at.z));
    if (world::fluid_family(fluid) == world::fluid::kLavaFamily &&
        hung_[hung_of_slot_[slot]].box.min[1] <
            static_cast<double>(at.y) + static_cast<double>(world::fluid_height(world_, fluid, at.x, at.y, at.z))) {
        const double where[3] = {ents_.x[row], y, ents_.z[row]};
        const entity::Cold* c = ents_.cold(row);
        const bool silent = c && (c->bits & entity::cold::kSilent);
        if (hurt(row, entity::damage_of(dmg::kLava), 4.0f)) {
            // Entity.lavaHurt: "playSound(SoundEvents.GENERIC_BURN, 0.4f, 2.0f + random.nextFloat() * 0.4f)"
            const float pitch = 2.0f + random_float() * 0.4f;
            if (!silent)
                play_sound(gen::sound::kEntityGenericBurn, cb::Sound::kSourceNeutral, where[0], where[1], where[2], 0.4f, pitch);
            return true;
        }
    }
    return burn_cushion(slot);
}

// Cushion.interact, of who does not sneak: who clicks on one that nobody sits on sits down on it, which is heard; one that is
// taken answers nothing.
Game::Used Game::sit_on_cushion(u32 pi, u32 row) {
    const u32 slot = ents_.slot[row];
    if (!ents_.riding.passengers(slot).empty()) return Used::kPass;
    if (!start_riding(pi, row)) return Used::kConsume;
    if (const u32 now = ents_.by_slot(slot); now != kNone)
        play_sound(gen::sound::kEntityCushionSit, cb::Sound::kSourceNeutral, ents_.x[now], ents_.y[now], ents_.z[now], 1.0f,
                   1.0f);
    return Used::kSuccessServer;
}

// Cushion.getCushionItemStackWithData, and getPickResult (without the name)
ItemStack Game::cushion_item(u32 row) const { return ItemStack(gen::item::kWhiteCushion + static_cast<u32>(ents_.fuse[row]), 1); }

}  // namespace server
