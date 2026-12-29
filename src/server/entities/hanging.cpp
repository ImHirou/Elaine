// SPDX-License-Identifier: GPL-3.0-or-later
// What hangs on a block: item frames, plain and glowing, and paintings - and what lies on one: a cushion, as far as it is one of
// them (what is its own is server/entities/cushions.cpp's).
//
// The rules are vanilla's, read from the 26.4 jar; each function names the method it follows:
//   BlockAttachedEntity (tick, skipAttackInteraction, hurtServer, kill, ignoreExplosion, move, push, setPos, what it saves),
//   HangingEntity (setDirection, recalculateBoundingBox, survives, canBePlaced, canCoexist, spawnAtLocation), ItemFrame,
//   GlowItemFrame, Painting, HangingEntityItem.useOn, ItemFrameItem.mayPlace, ComparatorBlock.getItemFrame
//
// One is a row of the entity table that nothing moves: it stands in still_grid_, where whoever looks for what may be hit finds
// it, and what it has beside its row is a Hung, by its slot (hung_of_slot_). Its box is by the face it hangs on and, of a
// painting, by the picture: Game::box_of asks for it here. What it shows - the way it faces, what a frame holds and how that is
// turned, which picture - is in columns of the table (entity::Store::set_hung and those behind it).
//
// It has no tick. All that vanilla does in one is to count to a hundred and look whether it still hangs; here each is in one
// of a hundred and one lists by the tick that count is up in (hung_due_), and a list is looked through in its own tick. (One
// whose chunk does not tick is passed by, and asked again a round later: vanilla's count stands still meanwhile.)
//
// It is made in four ways, all of which end in Game::hang: by its item, summoned, out of a chunk that comes back - and out of
// the tag generation left in the ship of an end city, or an import in its chunk (server/mobs/structure_mobs.cpp).
//
// Lightning does nothing to one (thunderHit is empty) - but to a cushion: Game::struck_by_lightning.
//
// What is NOT here: a frame that is read with something in it is heard as that is put in ("setItem(itemStack, false)" plays the
// sound wherever it is called from) - of one that a chunk brings, which nobody stands beside, or a command makes, which vanilla
// plays at (0, 0, 0), it is not played.
#include "server/entities/hanging.hpp"

#include <algorithm>
#include <cmath>

#include "base/few.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace painting = proto::gen::painting;
namespace st = world::state;

// ---------------------------------------------------------------------------- where it is

namespace hanging {

namespace {

// AABB.ofSize(position, x, y, z)
world::Aabb of_size(const double at[3], const double size[3]) {
    world::Aabb box;
    for (u32 a = 0; a < 3; ++a) box.min[a] = at[a] - size[a] / 2.0, box.max[a] = at[a] + size[a] / 2.0;
    return box;
}

// "Vec3.atCenterOf(blockPos).relative(direction, -0.46875)"
void against_wall(BlockPos pos, u32 dir, double at[3]) {
    at[0] = static_cast<double>(pos.x) + 0.5 + -kShiftToWall * static_cast<double>(world::kStepX[dir]);
    at[1] = static_cast<double>(pos.y) + 0.5 + -kShiftToWall * static_cast<double>(world::kStepY[dir]);
    at[2] = static_cast<double>(pos.z) + 0.5 + -kShiftToWall * static_cast<double>(world::kStepZ[dir]);
}

}  // namespace

world::Aabb frame_box(BlockPos pos, u32 dir, bool map) {
    double at[3];
    against_wall(pos, dir, at);
    const double side = static_cast<double>(map ? 1.0f : kFrameSide);
    const double size[3] = {world::kStepX[dir] ? kDepth : side, world::kStepY[dir] ? kDepth : side,
                            world::kStepZ[dir] ? kDepth : side};
    return of_size(at, size);
}

u32 widest_picture() {
    u32 widest = 1;
    for (const gen::painting::Variant& v : gen::painting::kVariants) widest = std::max({widest, u32{v.width}, u32{v.height}});
    return widest;
}

world::Aabb painting_box(BlockPos pos, u32 dir, i32 width, i32 height) {
    double at[3];
    against_wall(pos, dir, at);
    // offsetForPaintingSize: a picture that is an even number of blocks wide is half a block off, to its left and up
    // ("attachedToWall.relative(direction.getCounterClockWise(), horizontalOffset).relative(Direction.UP, verticalOffset)").
    const double aside = width % 2 == 0 ? 0.5 : 0.0, up = height % 2 == 0 ? 0.5 : 0.0;
    const u32 left = of_quarter(static_cast<i32>(quarter(dir)) + 3);
    at[0] += aside * static_cast<double>(world::kStepX[left]);
    at[2] += aside * static_cast<double>(world::kStepZ[left]);
    at[1] += up;
    const double size[3] = {world::kStepX[dir] ? kDepth : static_cast<double>(width), static_cast<double>(height),
                            world::kStepZ[dir] ? kDepth : static_cast<double>(width)};
    return of_size(at, size);
}

void centre_of(const world::Aabb& box, double at[3]) {
    for (u32 a = 0; a < 3; ++a) at[a] = box.min[a] + 0.5 * (box.max[a] - box.min[a]);  // Mth.lerp(0.5, min, max)
}

}  // namespace hanging

namespace {

// ItemFrame.hasFramedMap: "getItem().has(DataComponents.MAP_ID)"
bool holds_map(const ItemStack& stack) {
    return stack.has_patch() && item::effective(stack, item::component::kMapId).state == item::Patches::State::kSet;
}

world::Aabb box_for(u32 type, BlockPos pos, u32 dir, const ItemStack& framed, i32 variant) {
    if (entity::is_frame(type)) return hanging::frame_box(pos, dir, holds_map(framed));
    const painting::Variant& v = painting::kVariants[static_cast<u32>(variant)];
    return hanging::painting_box(pos, dir, v.width, v.height);
}

// What a frame of each kind sounds like (ItemFrame's and GlowItemFrame's get...Sound).
struct FrameSounds {
    u32 add, remove, rotate, place, breaks;
};
const FrameSounds& frame_sounds(u32 type) {
    static constexpr FrameSounds kPlain{gen::sound::kEntityItemFrameAddItem, gen::sound::kEntityItemFrameRemoveItem,
                                        gen::sound::kEntityItemFrameRotateItem, gen::sound::kEntityItemFramePlace,
                                        gen::sound::kEntityItemFrameBreak};
    static constexpr FrameSounds kGlowing{gen::sound::kEntityGlowItemFrameAddItem, gen::sound::kEntityGlowItemFrameRemoveItem,
                                          gen::sound::kEntityGlowItemFrameRotateItem, gen::sound::kEntityGlowItemFramePlace,
                                          gen::sound::kEntityGlowItemFrameBreak};
    return type == entity_type::kGlowItemFrame ? kGlowing : kPlain;
}

constexpr u32 kFacing = 1u << gen::entity_data::hanging_entity::kDirection;

constexpr bool is_vertical(u32 dir) { return dir == world::kUp || dir == world::kDown; }

// A stack of the item it was, with its name ("set(DataComponents.CUSTOM_NAME, getCustomName())").
ItemStack named_item(u32 item, std::span<const u8> name) {
    item::PatchBuilder named;
    if (!name.empty()) named.set(item::component::kCustomName, name);
    item::PatchId patch = 0;
    if (named.build(patch) != item::Verdict::kOk) patch = 0;
    return ItemStack(item, 1, patch);
}

}  // namespace

// ---------------------------------------------------------------------------- made, moved, gone

const Hung* Game::hung_of(u32 row) const {
    const u32 slot = ents_.slot[row];
    return slot < hung_of_slot_.size() && hung_of_slot_[slot] != kNone ? &hung_[hung_of_slot_[slot]] : nullptr;
}

// What was made in `slot` a moment ago hangs: a frame, or a painting (as its class makes one: empty, the first picture there
// is), in the block `pos`, facing `dir`. Nobody has been told of it.
void Game::hang(u32 slot, BlockPos pos, u32 dir) {
    if (hung_of_slot_.size() <= slot) hung_of_slot_.resize(std::max<usize>(ents_.slot_count(), slot + 1), kNone);
    hung_of_slot_[slot] = static_cast<u32>(hung_.size());
    Hung& h = hung_.emplace_back();
    h.slot = slot;
    h.pos = pos;
    // "if (ticksSinceLastCheck++ < 100) return": it is looked at in its hundred and first tick, the first being this loop's -
    // or, where the entities have had theirs, the next one's.
    h.due = static_cast<u8>((next_pass() + hanging::kCheckInterval) % hung_due_.size());
    hung_due_[h.due].push_back(slot);
    const u32 row = ents_.by_slot(slot);
    enter_still_grid(slot, ents_.x[row], ents_.z[row], entity_type::kInfo[ents_.type[row]].width);
    if (is_cushion(row)) {
        const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
        put_cushion(slot, at);
        ents_.flags[row] = static_cast<u16>(ents_.flags[row] & ~entity::flag::kNeedsSync);
    } else {
        face(slot, dir);
    }
    // (HangingEntity.DEFAULT_DIRECTION is what it is made as: one that faces to the south has not been set, and nobody is told.)
    if (dir == 3) ents_.dirty[row] &= ~kFacing;
    tracker_.created_as_it_is(row);
}

// HangingEntity.setDirection, ItemFrame's: it faces that way, is turned so, and its box is where that has it.
void Game::face(u32 slot, u32 dir) {
    const u32 row = ents_.by_slot(slot);
    // (A painting hangs on a wall: "Validate.isTrue(direction.getAxis().isHorizontal())". Who calls this has seen to it.)
    ents_.yaw[row] = is_vertical(dir) ? 0.0f : static_cast<float>(hanging::quarter(dir) * 90);
    ents_.pitch[row] = dir == world::kUp ? -90.0f : dir == world::kDown ? 90.0f : 0.0f;
    const BlockPos pos = hung_[hung_of_slot_[slot]].pos;
    ents_.set_hung(row, pack_block_pos(pos.x, pos.y, pos.z), dir);
    rehang(slot);
}

// recalculateBoundingBox: its box by the block it is in, the way it faces and what it shows - and it stands in the middle.
void Game::rehang(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    Hung& h = hung_[hung_of_slot_[slot]];
    h.box = box_for(ents_.type[row], h.pos, ents_.hung_dir(row), ents_.item[row], ents_.fuse[row]);
    double at[3];
    hanging::centre_of(h.box, at);
    ents_.x[row] = at[0], ents_.y[row] = at[1], ents_.z[row] = at[2];
    move_in_still_grid(slot, at[0], at[2]);
}

// BlockAttachedEntity.setPos: it is in the block that holds the place - a teleport, a tag that says where.
void Game::set_hung_pos(u32 slot, BlockPos pos) {
    const u32 row = ents_.by_slot(slot);
    Hung& h = hung_[hung_of_slot_[slot]];
    const u32 map = h.map;
    if (UNLIKELY(map != kNone)) unmark_frame(*maps_[map], slot);
    h.pos = pos;
    ents_.set_hung(row, pack_block_pos(pos.x, pos.y, pos.z), ents_.hung_dir(row));
    rehang(slot);
    if (UNLIKELY(map != kNone)) mark_frame(*maps_[map], h, ents_.hung_dir(row));
    ents_.flags[row] |= entity::flag::kNeedsSync;
}

// ...with the place itself, where that is a cushion: that is where it lies.
void Game::hung_goes(u32 slot, double x, double y, double z) {
    const double at[3] = {x, y, z};
    if (is_cushion(ents_.by_slot(slot))) return put_cushion(slot, at);
    set_hung_pos(slot, {floor_int(x), floor_int(y), floor_int(z)});
}

// It leaves the world, whatever became of it (Game::remove_entity).
void Game::unhang(u32 slot) {
    if (slot >= hung_of_slot_.size() || hung_of_slot_[slot] == kNone) return;
    frame_lets_go(slot, false);
    const u32 at = hung_of_slot_[slot];
    std::vector<u32>& due = hung_due_[hung_[at].due];
    if (const auto entry = std::find(due.begin(), due.end(), slot); entry != due.end()) due.erase(entry);
    hung_of_slot_[slot] = kNone;
    if (at + 1 != hung_.size()) {
        hung_[at] = hung_.back();
        hung_of_slot_[hung_[at].slot] = at;
    }
    hung_.pop_back();
}

// ---------------------------------------------------------------------------- does it still hang

// HangingEntity.canCoexist: does no other touch the box that faces the same way - or is, `strict`, of the same kind?
bool Game::hung_alone(u32 type, const world::Aabb& box, u32 dir, u32 but, bool strict) const {
    const double reach = static_cast<double>(still_half_width_);
    bool alone = true;
    still_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                         push_cell_of(box.max[2] + reach), [&](u32 slot) {
                             if (slot == but || slot >= hung_of_slot_.size() || hung_of_slot_[slot] == kNone) return;
                             const u32 row = ents_.by_slot(slot);
                             if (!entity::hangs(ents_.type[row]) || out_of_search(ents_.y[row], box.max[1])) return;
                             if (!(strict && ents_.type[row] == type) && ents_.hung_dir(row) != dir) return;
                             if (world::intersects(hung_[hung_of_slot_[slot]].box, box)) alone = false;
                         });
    return alone;
}

// HangingEntity.isSupportingBlock: "state.isSolid() || DiodeBlock.isDiode(state)"
static bool holds_hung(BlockState state) { return world::is_solid(state) || (st::kRedstone[state] & st::kDiode) != 0; }

// survives, of one of that type in the block `pos`, facing `dir`, that has the box `box`; `but`: itself - or kNone where it is
// not made yet: then it is canBePlaced, "level().noBorderCollision(this, getPopBox()) && survives()". (One that hangs already the
// border does nothing to.)
bool Game::hung_fits(u32 type, BlockPos pos, u32 dir, const world::Aabb& box, u32 but) const {
    // (Who asks is an entity where it hangs: scaffolding stops nobody who is not above it.)
    world::Who who;
    who.somebody = true, who.bottom = box.min[1] + 0.5 * (box.max[1] - box.min[1]);
    // (Where it is is the middle of its box.)
    const auto at_border = [&](const world::Aabb& in) {
        return but == kNone &&
               world::border_meets(world_.border(), (in.min[0] + in.max[0]) / 2.0, (in.min[2] + in.max[2]) / 2.0, in);
    };
    if (entity::is_frame(type)) {
        // ItemFrame.survives - with getPopBox, which is a small frame's whatever it holds
        const world::Aabb small = hanging::frame_box(pos, dir, false);
        if (!world::no_collision(world_, small, world::kAskSections, who) || at_border(small)) return false;
        const BlockState behind =
            world_.block(pos.x - world::kStepX[dir], pos.y - world::kStepY[dir], pos.z - world::kStepZ[dir]);
        if (!world::is_solid(behind) && (is_vertical(dir) || !(st::kRedstone[behind] & st::kDiode))) return false;
        return hung_alone(type, small, dir, but, false);
    }
    if (!world::no_collision(world_, box, world::kAskSections, who) || at_border(box)) return false;
    // calculateSupportBox: "getBoundingBox().move(getDirection().step().mul(-0.5f)).deflate(1.0E-7)", and every block it is in
    world::Aabb behind = box;
    const double move[3] = {-0.5 * world::kStepX[dir], -0.5 * world::kStepY[dir], -0.5 * world::kStepZ[dir]};
    i32 lo[3], hi[3];
    for (u32 a = 0; a < 3; ++a) {
        behind.min[a] = behind.min[a] + move[a] + 1.0E-7, behind.max[a] = behind.max[a] + move[a] - 1.0E-7;
        lo[a] = floor_int(behind.min[a]), hi[a] = floor_int(behind.max[a]);
    }
    for (i32 x = lo[0]; x <= hi[0]; ++x)  // (sixteen blocks by sixteen, at the most: hanging::widest_picture)
        for (i32 y = lo[1]; y <= hi[1]; ++y)
            for (i32 z = lo[2]; z <= hi[2]; ++z)
                if (!holds_hung(world_.block(x, y, z))) return false;
    return hung_alone(type, box, dir, but, true);
}

bool Game::hung_survives(u32 row) const {
    const Hung& h = *hung_of(row);
    if (is_cushion(row)) return cushion_stays(h.box);
    return h.fixed || hung_fits(ents_.type[row], h.pos, ents_.hung_dir(row), h.box, h.slot);
}

// BlockAttachedEntity.tick, of those whose count is up in this pass over the entities: what is gone from behind it, or came to
// be where it is, takes it down - "discard(); dropItem(level, null)". (checkBelowWorld, which vanilla asks every tick, with it.)
void Game::tick_hung() {
    std::vector<u32>& due = hung_due_[entity_tick_ % hung_due_.size()];
    // (In the order they came, as vanilla ticks them: of two in one place the first is asked first, and goes.)
    for (usize i = 0; i < due.size();) {
        const u32 slot = due[i], row = ents_.by_slot(slot);
        const world::Chunk* chunk = world_.find(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]));
        if (chunk && chunk->entity_ticking()) {
            if (UNLIKELY(ents_.y[row] < static_cast<double>(world_.min_y() - 64)))
                remove_entity(slot);  // Entity.onBelowWorld
            else if (!(is_cushion(row) && check_cushion(slot)) && !hung_survives(row))
                take_down(slot, kNone, false);
        }
        if (i < due.size() && due[i] == slot) ++i;  // (one that is gone has left the list, and the next is in its place)
    }
}

// ---------------------------------------------------------------------------- taken down

// HangingEntity.spawnAtLocation: an item in front of it - and of a frame that hangs from a ceiling, a quarter of a block under it
// (ItemFrame.dropItem: "getDirection() == Direction.DOWN ? -0.25f : 0.0f").
void Game::drop_before(const double at[3], u32 dir, ItemStack stack) {
    spawn_item(std::move(stack), at[0] + static_cast<double>(static_cast<float>(world::kStepX[dir]) * hanging::kDropOffset),
               at[1] + (dir == world::kDown ? -0.25 : 0.0),
               at[2] + static_cast<double>(static_cast<float>(world::kStepZ[dir]) * hanging::kDropOffset), 10);
}

void Game::hung_sound(u32 row, u32 sound) {
    const entity::Cold* c = ents_.cold(row);
    if (c && (c->bits & entity::cold::kSilent)) return;  // Entity.playSound: "if (!isSilent())"
    play_sound(sound, cb::Sound::kSourceNeutral, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
}

// BlockAttachedEntity.kill(level, source): "lastDamageSource = source; kill(level)", which is Entity's - "remove(KILLED);
// gameEvent(ENTITY_DIE)" - behind a frame's removeFramedMap. (That event is of what dies; whoever is angry at one asks it for the
// source: ServerLevel's getLastDamagingEntity. Here the event names `by` for that.)
void Game::kill_hung(u32 row, u32 by) {
    frame_lets_go(ents_.slot[row], true);
    kill_entity(row, by);
}

// It goes, and what it is lies there: kill (`killed`; or discard) and dropItem(level, causedBy) - `by`: who did it, by its row, a
// player or whatever else, kNone where nobody did. With the rule entity_drops off nothing lies there - and a painting, which
// asks that first, is not heard to break either.
void Game::take_down(u32 slot, u32 by, bool killed) {
    const u32 row = ents_.by_slot(slot), type = ents_.type[row], dir = ents_.hung_dir(row);
    const Hung h = hung_[hung_of_slot_[slot]];
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    const bool frame = entity::is_frame(type), keeps = !entity_drops_ || (by < players_.size() && players_[by].instabuild());
    const entity::Handle who = by == kNone ? entity::Handle{} : ents_.handle(by);  // (what goes, and what it drops, move rows)
    const bool cushion = is_cushion(row), struck = by != kNone && ents_.type[by] == entity_type::kLightningBolt;
    const u32 color = cushion ? static_cast<u32>(ents_.fuse[row]) : 0;
    ItemStack framed = ents_.item[row];
    std::vector<u8> name;
    bool silent = false;
    if (const entity::Cold* c = ents_.cold(row)) name = c->name, silent = (c->bits & entity::cold::kSilent) != 0;
    if (killed) {
        kill_hung(row, by);
    } else {
        frame_lets_go(slot, true);  // removeFramedMap
        remove_entity(slot);
    }
    if (cushion) {  // Cushion.dropItem: it is heard, bits of its wool fly, and it lies where it was
        const entity_type::Info& info = entity_type::kInfo[type];
        if (!silent) play_sound(gen::sound::kEntityCushionBreak, cb::Sound::kSourceNeutral, at[0], at[1], at[2], 1.0f, 1.0f);
        const double wide = static_cast<double>(info.width / 4.0f), high = static_cast<double>(info.height / 4.0f);
        send_particles(gen::particle::kBlock, at[0], at[1] + static_cast<double>(info.height) * 0.6666666666666666, at[2], 10,
                       wide, high, wide, 0.05, 0, gen::block::kWhiteWool + color);
        if (keeps) return;
        const u32 item = spawn_item(named_item(gen::item::kWhiteCushion + color, name), at[0], at[1], at[2], 10);
        if (struck && item != kNone)
            keep_safe(ents_.by_slot(item), 20);  // "itemEntity.setInvulnerableTime(20)", of a LightningBolt
        return;
    }
    if (!silent && (frame || entity_drops_))
        play_sound(frame ? frame_sounds(type).breaks : gen::sound::kEntityPaintingBreak, cb::Sound::kSourceNeutral, at[0], at[1],
                   at[2], 1.0f, 1.0f);
    if (!frame) {
        if (!keeps) drop_before(at, dir, named_item(gen::item::kPainting, name));
        return;
    }
    // ItemFrame.dropItem(level, causedBy, true). Of one that is fixed nothing: "if (this.fixed) return".
    if (!h.fixed) {
        update_neighbour_for_output_signal(h.pos, world::block_of(world::kAir));  // setItem(ItemStack.EMPTY)
        if (!keeps) {
            drop_before(
                at, dir,
                named_item(type == entity_type::kGlowItemFrame ? gen::item::kGlowItemFrame : gen::item::kItemFrame, name));
            if (!framed.empty() && random_float() < h.drop_chance) drop_before(at, dir, std::move(framed));
        }
    }
    game_event(events::kBlockChange, at[0], at[1], at[2], by == kNone ? kNone : ents_.resolve(who));  // (of a fixed one, too)
}

// ItemFrame.setItem(stack, true): one of the stack is in it - or nothing is -, and the comparators behind it look again.
void Game::set_framed(u32 row, ItemStack stack) {
    const u32 slot = ents_.slot[row];
    const bool some = !stack.empty();
    ents_.set_framed(row, some ? stack.with_count(1) : ItemStack());
    tracker_.answers_for(row);
    rehang(slot);
    frame_takes(slot);
    if (some) hung_sound(row, frame_sounds(ents_.type[row]).add);
    update_neighbour_for_output_signal(hung_[hung_of_slot_[slot]].pos, world::block_of(world::kAir));
}

// hurtServer, of a frame and of a painting: whatever hurts it, and however little, takes it down - but a frame that holds
// something loses that first, unless a blast hits it. Not by a mob, but for what a frame holds, where the rule mob_griefing is
// off (BlockAttachedEntity.hurtServer, which ItemFrame's comes to behind that).
bool Game::hurt_hung(u32 row, const DamageSource& source) {
    const u32 slot = ents_.slot[row], np = static_cast<u32>(players_.size());
    const u32 cause = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);  // source.getEntity()
    const u32 by = cause < np ? cause : kNone;                                                  // ...if that is a player
    const Hung& h = hung_[hung_of_slot_[slot]];
    // Cushion.isBreakingDeniedFor: "source.getEntity() instanceof Player player && !player.mayBuild()"
    // - or isBreakingDeniedAtPosFor: "... && !level.mayInteract(player, this.pos)"
    if (UNLIKELY(is_cushion(row)) && by != kNone && (!players_[by].may_build() || !may_interact(h.pos))) return false;
    // canHurtWhenFixed: "source.is(DamageTypeTags.BYPASSES_INVULNERABILITY) || source.isCreativePlayer()"
    if (h.fixed && !source.is(dmg::kTagBypassesInvulnerability) && !(by != kNone && players_[by].instabuild())) return false;
    if (invulnerable_to_base(row, source)) return false;
    if (entity::is_frame(ents_.type[row]) && !h.fixed && !source.is(dmg::kTagIsExplosion) && !ents_.item[row].empty()) {
        // dropItem(level, source.getEntity(), false), and it is heard to be taken out
        const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
        const u32 dir = ents_.hung_dir(row);
        const float chance = h.drop_chance;
        ItemStack framed = ents_.item[row];
        const entity::Handle self = ents_.handle(row), who = cause == kNone ? entity::Handle{} : ents_.handle(cause);
        set_framed(row, {});
        if (entity_drops_ && !(by != kNone && players_[by].instabuild()) && random_float() < chance)
            drop_before(at, dir, std::move(framed));
        if (const u32 now = ents_.resolve(self); now != kNone) {
            game_event_of(events::kBlockChange, now, cause == kNone ? kNone : ents_.resolve(who));
            hung_sound(now, frame_sounds(ents_.type[now]).remove);
        }
        return true;
    }
    if (spared_by_rule(source)) return false;
    take_down(slot, cause);
    return true;
}

// BlockAttachedEntity.skipAttackInteraction: a player's hit is no attack, but takes it down where it can - "hurtOrSimulate(
// damageSources().playerAttack(player), 0.0F)" -, whatever is in the hand and however rested the arm is. False: it could not,
// and the attack goes on.
bool Game::hung_struck(u32 pi, u32 row) {
    if (UNLIKELY(!may_interact(hung_of(row)->pos))) return true;  // "if (!level().mayInteract(player, pos)) return true"
    DamageSource source = entity::damage_of(dmg::kPlayerAttack);
    source.cause = source.direct = ents_.slot[pi];
    return hurt_hung(row, source);
}

// BlockAttachedEntity.push and move: what would send it anywhere takes it down - but a frame that is fixed.
void Game::push_hung(u32 row) {
    const u32 slot = ents_.slot[row];
    if (!hung_[hung_of_slot_[slot]].fixed) take_down(slot, kNone);
}

// ---------------------------------------------------------------------------- a hand on it

// ItemFrame.interact: what the hand holds goes into an empty one - but no map that is full of marks
// ("data.isTrackedCountOverLimit( 256)"; of a map that is another dimension's nobody here knows) -; what is in it is turned by an
// eighth. (A painting: PASS.)
Game::Used Game::use_frame(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    if (hung_of(row)->fixed) return Used::kPass;
    if (ents_.item[row].empty()) {
        const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (held.empty()) return Used::kPass;
        if (const i32 map = map_id_of(held); map >= 0 && maps_[static_cast<u32>(map)]->full_of_marks()) return Used::kFail;
        if (!may_use(pi, held)) return Used::kFail;
        set_framed(row, held);
        game_event_of(events::kBlockChange, row, pi);
        consume(pi, hand);
        return Used::kSuccess;
    }
    hung_sound(row, frame_sounds(ents_.type[row]).rotate);
    ents_.set_framed_turn(row, (ents_.fuse[row] + 1) % hanging::kTurns);
    update_neighbour_for_output_signal(hung_of(row)->pos, world::block_of(world::kAir));
    game_event_of(events::kBlockChange, row, pi);
    return Used::kSuccess;
}

// getPickResult: what is in a frame, or the frame - with its name -, or a painting.
ItemStack Game::picked_hung(u32 row) const {
    const u32 type = ents_.type[row];
    if (is_cushion(row)) return cushion_item(row);
    if (!entity::is_frame(type)) return ItemStack(gen::item::kPainting, 1);
    if (!ents_.item[row].empty()) return ents_.item[row];
    const entity::Cold* c = ents_.cold(row);
    return named_item(type == entity_type::kGlowItemFrame ? gen::item::kGlowItemFrame : gen::item::kItemFrame,
                      c ? std::span<const u8>(c->name) : std::span<const u8>());
}

// ComparatorBlock.getItemFrame, getAnalogOutput: what the frame says that hangs in the block `at` and faces as the comparator
// does - nothing where there is none, or more than one (INT32_MIN).
i32 Game::frame_signal(BlockPos at, u32 dir) const {
    if (LIKELY(hung_.empty())) return INT32_MIN;
    const world::Aabb cell{{static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z)},
                           {static_cast<double>(at.x + 1), static_cast<double>(at.y + 1), static_cast<double>(at.z + 1)}};
    const double reach = static_cast<double>(still_half_width_);
    u32 found = 0;
    i32 says = INT32_MIN;
    still_grid_.for_each(push_cell_of(cell.min[0] - reach), push_cell_of(cell.min[2] - reach), push_cell_of(cell.max[0] + reach),
                         push_cell_of(cell.max[2] + reach), [&](u32 slot) {
                             const u32 row = ents_.by_slot(slot);
                             if (!entity::is_frame(ents_.type[row]) || ents_.hung_dir(row) != dir ||
                                 out_of_search(ents_.y[row], cell.max[1]) || !world::intersects(hung_of(row)->box, cell))
                                 return;
                             ++found;
                             says = ents_.item[row].empty() ? 0 : ents_.fuse[row] % hanging::kTurns + 1;
                         });
    return found == 1 ? says : INT32_MIN;
}

// ---------------------------------------------------------------------------- its item

// Painting.create: of the pictures that fit there (#placeable) one of the largest, by a draw. kNone: none does.
u32 Game::draw_painting(BlockPos pos, u32 dir) {
    base::Few<u32, 2 * painting::kCount> fits(reg::painting_variant::count());
    u32 n = 0;
    i32 largest = 0;
    reg::each(reg::registries[reg::painting_variant::kRegistry], [&](u32 i) {
        const painting::Variant& v = painting::kVariants[i];
        const i32 area = v.width * v.height;
        // (What is smaller than one that fits is out of it whether it fits or not.)
        if (!v.placeable || area < largest ||
            !hung_fits(entity_type::kPainting, pos, dir, hanging::painting_box(pos, dir, v.width, v.height), kNone))
            return;
        if (area > largest) largest = area, n = 0;
        fits[n++] = i;
    });
    return n ? fits[random_int(n)] : kNone;
}

// HangingEntityItem.useOn: against the face that was clicked, as the stack's components and its ENTITY_DATA have it - if it
// hangs there then.
Game::Used Game::hang_item(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const u32 dir = u.direction;
    const BlockPos pos{u.pos.x + world::kStepX[dir], u.pos.y + world::kStepY[dir], u.pos.z + world::kStepZ[dir]};
    const bool frame = held.info().kind == gen::item_kind::kItemFrame;
    // mayPlace: a painting on a wall alone; a frame wherever a block could be ("isInsideBuildHeight(blockPos)"). (Player.
    // mayUseItemAt: who may not build does not come here.)
    if (frame ? pos.y < world_.min_y() || pos.y > world_.max_y() : is_vertical(dir)) return Used::kFail;
    if (!may_use(pi, held) || ents_.full()) return Used::kFail;
    const u32 type = !frame                                     ? entity_type::kPainting
                     : held.item() == gen::item::kGlowItemFrame ? entity_type::kGlowItemFrame
                                                                : entity_type::kItemFrame;
    u32 variant = 0;
    if (!frame) {
        if ((variant = draw_painting(pos, dir)) == kNone) return Used::kConsume;
        // applyImplicitComponents: the picture the stack says, over the one that was drawn
        if (const item::Patches::Found said = item::effective(held, item::component::kPaintingVariant);
            said.state == item::Patches::State::kSet && !said.value.empty()) {
            Reader r(said.value);
            if (const u32 id = r.varint(); r.ok && id >= 1 && id <= reg::painting_variant::count()) variant = id - 1;
        }
    }
    // updateCustomEntityTag: "if (entity.getType() != entityData.type()) return" - and what else there is, is loaded into it.
    const EggType data = egg_type(held);
    const bool told = data.ok && data.type == type && !data.rest.empty();
    if (!told && !hung_fits(type, pos, dir, box_for(type, pos, dir, {}, static_cast<i32>(variant)), kNone)) return Used::kConsume;

    const u32 slot = make_hung(type, pos, dir);
    u32 row = ents_.by_slot(slot);
    if (!frame) ents_.set_painting(row, variant), rehang(slot);
    name_after_stack(row, held);
    if (told) {
        nbt::Doc doc;
        std::string why;
        if (doc.parse(data.rest, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound ||
            !load_over(slot, doc.root(), why) || !hung_survives(ents_.by_slot(slot))) {
            frame_lets_go(slot, true);  // (in vanilla it was in no world yet: the map it was loaded with has no mark of it)
            remove_entity(slot);
            return Used::kConsume;
        }
        row = ents_.by_slot(slot);
        if (!ents_.item[row].empty()) hung_sound(row, frame_sounds(type).add);  // (as it was loaded)
    }
    tracker_.created_as_it_is(row);
    tracker_.answers_for(row);
    hung_sound(row, frame ? frame_sounds(type).place : gen::sound::kEntityPaintingPlace);
    game_event_of(events::kEntityPlace, row, pi);
    consume(pi, u.hand);
    return Used::kSuccess;
}

// A new one, of its type, in that block.
u32 Game::make_hung(u32 type, BlockPos pos, u32 dir) {
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    double at[3];
    hanging::centre_of(box_for(type, pos, dir, {}, 0), at);
    entity::Store::Moves moved;
    const u32 slot = ents_.slot[tracker_.spawn(type, false, uuid, at[0], at[1], at[2], 0.0f, 0.0f, moved)];
    hang(slot, pos, dir);
    return slot;
}

// ---------------------------------------------------------------------------- its tag

// What the classes read (readAdditionalSaveData): BlockAttachedEntity's "block_pos"; ItemFrame's "Item", "ItemRotation",
// "ItemDropChance", "Facing" (Direction.LEGACY_ID_CODEC: down where there is none), "Invisible", "Fixed"; Painting's "facing"
// (LEGACY_ID_CODEC_2D: south), "variant" (what it was, where there is none). False: a stack that is not read here.
bool Game::read_hung_tag(u32 type, nbt::Tag tag, EntityTag& out, std::string& why) {
    HungTag& h = out.hung;
    h.has_pos = three_ints(tag.get("block_pos"), h.pos);
    if (entity::is_frame(type)) {
        const nbt::Tag facing = tag.get("Facing");
        h.dir = static_cast<u8>(facing.numeric() ? hanging::of_number(static_cast<i8>(facing.as_int())) : u32{world::kDown});
        h.turn = static_cast<i8>(int_or(tag, "ItemRotation", 0)) % hanging::kTurns;
        if (const nbt::Tag chance = tag.get("ItemDropChance"); chance.numeric()) h.drop_chance = chance.as_float();
        h.fixed = bool_or(tag, "Fixed", false);
        out.invisible = bool_or(tag, "Invisible", false);
        if (out.invisible) out.cold.bits |= entity::cold::kInvisible;
        if (const nbt::Tag stack = tag.get("Item"))
            if (item::stack_from_nbt(stack, out.item, true) == item::Verdict::kUnsupported) {
                why = "Items with components this server does not read";
                return false;
            }
        return true;
    }
    if (type == entity_type::kCushion) {  // "read("color", DyeColor.CODEC).orElse(DEFAULT_COLOR)"
        const u8 color = named_entry(tag, "color", hanging::kDyes, false);
        h.color = color ? static_cast<u8>(color - 1) : u8{0};
        return true;
    }
    const nbt::Tag facing = tag.get("facing");
    h.dir = static_cast<u8>(facing.numeric() ? hanging::of_quarter(static_cast<i8>(facing.as_int())) : hanging::of_quarter(0));
    h.variant = named_entry(tag, "variant", reg::painting_variant::names(), true);
    return true;
}

// "storedPos.closerThan(this.blockPosition(), 16.0)": may what stands in the block `at` be said to hang in `stored`? (As doubles:
// a tag's int may be any.)
bool Game::hung_near(const i32 stored[3], BlockPos at) {
    const double x = static_cast<double>(stored[0]) - static_cast<double>(at.x),
                 y = static_cast<double>(stored[1]) - static_cast<double>(at.y),
                 z = static_cast<double>(stored[2]) - static_cast<double>(at.z);
    return x * x + y * y + z * z < 16.0 * 16.0;
}

// ...onto the one that was made for it, or is loaded over (Game::load_over), of which nobody has been told yet - or that is in
// the world (EntityTag::live).
void Game::apply_hung_tag(u32 slot, EntityTag& t) {
    const u32 row = ents_.by_slot(slot);
    Hung& h = hung_[hung_of_slot_[slot]];
    // "if (storedPos == null || !storedPos.closerThan(blockPosition(), 16.0)) { LOGGER.error(...); return; }": it stays in the
    // block that holds its `Pos`. (Who is put somewhere behind the load has no `block_pos`: Game::summon.)
    const BlockPos stored{t.hung.pos[0], t.hung.pos[1], t.hung.pos[2]};
    if (t.hung.has_pos && stored != h.pos &&
        hung_near(t.hung.pos, {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])})) {
        if (LIKELY(h.map == kNone) || is_cushion(row))
            h.pos = stored;
        else
            set_hung_pos(slot, stored);  // (the map it shows has a mark where it hung)
    }
    if (is_cushion(row)) return ents_.set_cushion(row, t.hung.color);
    if (entity::is_frame(ents_.type[row])) {
        ents_.set_framed(row, t.item.empty() ? ItemStack() : t.item.with_count(1));
        t.item = {};
        // "setItem(itemStack, false)": "if (!itemStack.isEmpty()) playSound(getAddItemSound(), 1.0f, 1.0f)" - whether or not it
        // is another. (Of one that is only just made nobody hears it: hang. Whether it is silent this tag says.)
        if (UNLIKELY(t.live) && !ents_.item[row].empty() && !(t.cold.bits & entity::cold::kSilent))
            play_sound(frame_sounds(ents_.type[row]).add, cb::Sound::kSourceNeutral, ents_.x[row], ents_.y[row], ents_.z[row],
                       1.0f, 1.0f);
        ents_.set_framed_turn(row, t.hung.turn);
        h.drop_chance = t.hung.drop_chance, h.fixed = t.hung.fixed;
        ents_.set_shared_flag(row, entity::shared_flag::kInvisible, t.invisible);
    } else if (t.hung.variant) {
        ents_.set_painting(row, t.hung.variant - 1u);
    }
    face(slot, t.hung.dir);
    if (t.hung.dir == 3 && LIKELY(!t.live)) ents_.dirty[row] &= ~kFacing;  // (Game::hang)
    if (entity::is_frame(ents_.type[row])) frame_takes(slot);
    if (LIKELY(!t.live)) tracker_.created_as_it_is(row);
}

// addAdditionalSaveData of each: what a client is shown of it with /data get, and what its chunk keeps.
void Game::write_hung_tag(u32 row, nbt::Writer& w) const {
    const u32 type = ents_.type[row];
    if (!entity::is_attached(type)) return;
    const Hung& h = *hung_of(row);
    const u32 dir = ents_.hung_dir(row);
    const i32 pos[3] = {h.pos.x, h.pos.y, h.pos.z};
    if (type == entity_type::kCushion) {
        w.put_int_array("block_pos", pos);
        w.put_string("color", hanging::kDyes[static_cast<u32>(ents_.fuse[row])]);
        return;
    }
    if (!entity::is_frame(type)) {
        w.put_byte("facing", static_cast<i8>(hanging::quarter(dir)));
        w.put_int_array("block_pos", pos);
        w.put_string("variant", reg::painting_variant::names()[static_cast<u32>(ents_.fuse[row])]);
        return;
    }
    w.put_int_array("block_pos", pos);
    if (!ents_.item[row].empty()) {
        w.begin_compound("Item");
        item::stack_to_nbt(ents_.item[row], w);
        w.end_compound();
    }
    w.put_byte("ItemRotation", static_cast<i8>(ents_.fuse[row]));
    w.put_float("ItemDropChance", h.drop_chance);
    w.put_byte("Facing", static_cast<i8>(dir));
    w.put_byte("Invisible", (ents_.shared_flags[row] >> entity::shared_flag::kInvisible) & 1);
    w.put_byte("Fixed", h.fixed);
}

}  // namespace server
