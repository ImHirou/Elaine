// SPDX-License-Identifier: GPL-3.0-or-later
// Fishing: the rod, and the hook on its line. Ports of (26.3):
//   FishingRodItem.use, FishingHook (its constructor, tick, shouldStopFishing, checkCollision, canHitEntity, onHitEntity,
//   onHitBlock, setHookedEntity, retrieve, pullEntity, onSyncedDataUpdated, updateOwnerInfo), LootTable.getRandomItems of
//   BuiltInLootTables.FISHING. What bites and when, and whether the water is open: server/entities/fishing.hpp; how a hook flies
//   and floats: phys::hook_*.
//
// A hook is a Shot (server/entities/projectiles.cpp): add_shot makes it, tick_shot hands it its tick, remove_shot ends it; the
// rest of it is a FishingHook by its slot (hooks_). It is one player's, who has one at a time (Player::fishing), and it is gone
// in the tick that one is: dead, a spectator, without a rod in either hand, further than 32 blocks from it, or out of this
// level. No chunk keeps one (its type says noSave: server/save/persist.cpp), no command makes one (noSummon), no portal takes
// it (canUsePortal: Game::can_use_portal), and a tag says nothing of it and is told nothing (its own two are empty).
//
// The line, how its holder stands with it, and the hook's flight between two updates are the client's own, by whose the hook is
// - which its add_entity says -, whom it is in, and whether something bites (entity data 8 and 9). Its client runs the same tick,
// with the same random source where that shows: synchronizedRandom is seeded anew every tick, from the hook's UUID and the
// level's game time, so that a hook that is pulled under goes as deep on both sides.
//
// Whom it is in it pulls on both sides as well: here all that is not steered by a client gets its velocity (canSimulateMovement;
// a player too, whose client is told nothing of that), and entity event 31 has every client that sees the hook do the same -
// which is how a player that is hooked comes flying.
//
// A player who goes to another dimension has the hook out still (let_go_of_hook): the next use of a rod there draws it in, for
// nothing. In vanilla it does more where the coordinates its player has there are within 32 blocks of its own - it brings what
// it is in or what bites, and floats on meanwhile where somebody else is near: here it brings nothing and is gone with its next
// tick (a game knows nobody else's players).
//
#include "server/entities/fishing.hpp"
#include "server/entities/enchantment_effects.hpp"

#include <cmath>
#include <utility>

#include "base/among.hpp"
#include "item/ammo.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_level.hpp"
#include "server/note.hpp"
#include "server/records/criteria.hpp"
#include "server/shared.hpp"
#include "world/fluid.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

constexpr u8 kEventPulled = 31;  // EntityEvent.FISHING_ROD_REEL_IN: whoever sees the hook pulls what it is in, as is done here
constexpr i32 kMostLife = 1200;
constexpr double kLongestLine = 1024.0;                               // squared
constexpr std::string_view kSequence = "minecraft:gameplay/fishing";  // LootTable.randomSequence of the table

double distance2(const double a[3], const double b[3]) {
    const double dx = b[0] - a[0], dy = b[1] - a[1], dz = b[2] - a[2];
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace

OpenWater open_water_of(BlockState s) {
    if (world::is_air(s) || world::block_of(s) == world::block_of(static_cast<BlockState>(gen::block::kLilyPad)))
        return OpenWater::kAbove;
    // "fluidState.is(FluidTags.WATER) && fluidState.isSource() && state.getCollisionShape(level, pos).isEmpty()". (What is
    // `dynamic` has a shape, and its place says where: a dripstone.)
    bool dynamic = false;
    const bool open = world::holds_water_source(s) && world::collision_boxes(s, dynamic).empty() && !dynamic;
    return open ? OpenWater::kInside : OpenWater::kInvalid;
}

// ---------------------------------------------------------------------------- the rod

// Player.fishing: the slot of the hook the player has out, kNone for none.
u32 Game::hook_of(u32 pi) const {
    const u32 row = ents_.resolve(players_[pi].fishing);
    if (LIKELY(row == kNone)) return kNone;
    const u32 slot = ents_.slot[row];
    return is_shot(slot) && shots_[slot].kind == kShotHook ? slot : kNone;
}

// A hook that a player has out and that is not where it is. `player.fishing` is the hook until that is discarded, and there are
// two ways for one not to be: it stands in the dimension its player has left, where nothing ticks once nobody is near -
// Player.fishing goes along with the player -, or it left the world with its chunk (setRemoved(UNLOADED_TO_CHUNK), which is no
// `remove`). Either way the player's next use draws it in from there: this is the discard of it. And who comes back from death
// (another ServerPlayer) or leaves the server lets go of it: here at once, in vanilla with the hook's next tick, which finds no
// player.
void Game::let_go_of_hook(u32 pi) {
    const u32 slot = hook_of(pi);
    Note note;
    note.hook = std::exchange(players_[pi].fishing, 0);
    if (slot != kNone) return remove_shot(slot);
    const u32 there = entity::handle_dimension(note.hook);
    if (there == dimension_) return;
    note.kind = Note::kHookGone;
    note.to = static_cast<u8>(there);
    note.who_hi = players_[pi].uuid.hi, note.who_lo = players_[pi].uuid.lo;
    send_note(note, {});
}

// ...and the word of that, where the hook is - or, of one that has gone by itself, where its player is.
void Game::on_hook_gone(Note note) {
    if (note.to != Note::kWhoHas) {
        const u32 row = ents_.resolve(note.hook);
        if (row == kNone) return;  // (it has left with its chunk meanwhile)
        const u32 slot = ents_.slot[row];
        if (is_shot(slot) && shots_[slot].kind == kShotHook) remove_shot(slot);
        return;
    }
    for (Player& p : players_) {
        if (p.uuid.hi != note.who_hi || p.uuid.lo != note.who_lo) continue;
        if (p.fishing == note.hook) p.fishing = 0;
        return;
    }
    if (++note.hops < 4) send_note(note, {});  // (it is on its way somewhere: the hub knows where to - as Game::on_pull has it)
}

// FishingRodItem.use: the hook that is out is drawn in, and the rod wears by what that did; or one is cast. Its sound either way.
Game::Used Game::use_fishing_rod(u32 pi, const ItemStack& held, u32 hand) {
    const auto heard = [&](u32 sound, float volume) {
        play_sound(sound, cb::Sound::kSourceNeutral, ents_.x[pi], ents_.y[pi], ents_.z[pi], volume,
                   0.4f / (random_float() * 0.4f + 0.8f));
    };
    if (players_[pi].fishing != 0) {
        const u32 hook = hook_of(pi);
        i32 wear = 0;
        if (LIKELY(hook != kNone))
            wear = draw_in_hook(pi, hook, held);
        else
            let_go_of_hook(pi);  // (retrieve: it is too far off, "discard()", 0 - and heard as any other)
        hurt_and_break(pi, hand, wear);
        heard(gen::sound::kEntityFishingBobberRetrieve, 1.0f);
        // "itemStack.causeUseVibration(player, ITEM_INTERACT_FINISH)" - of a rod that has not broken: what is no stack is
        // unheard.
        use_vibration(pi, equipment(pi, hand == 0 ? item::equip::kMainhand : item::equip::kOffhand), events::kItemInteractFinish);
        return Used::kSuccess;
    }
    if (UNLIKELY(ents_.full())) return Used::kFail;
    heard(gen::sound::kEntityFishingBobberThrow, 0.5f);
    // new FishingHook(player, level, luck, lureSpeed) - which takes nothing of how fast its player goes.
    const double from[3] = {ents_.x[pi], eye_y(pi), ents_.z[pi]};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::Motion m{};
    float rot[2];
    phys::hook_cast(m, rot, from, ents_.pitch[pi], ents_.yaw[pi], drawn);
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot =
        add_shot(entity_type::kFishingBobber, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1], ItemStack{}, pi);
    FishingHook& h = *hooks_.find(slot);
    h.luck = Enchants::fishing_luck(*this, held, pi);
    h.lure = Enchants::fishing_lure_ticks(*this, held, pi);
    // Projectile.applyOnProjectileSpawned(level, rod): one with flame - by a command - has a hook that burns.
    spawned_of(slot, held);
    award_stat(pi, stat::used(gen::item::kFishingRod));  // (one that is drawn in again is not counted)
    use_vibration(pi, held, events::kItemInteractStart);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- made and gone

// ...of a hook that add_shot makes: what it has beside its Shot, and whose it is - "setOwner(player)": "updateOwnerInfo(this)".
void Game::fishing_hook_made(u32 slot, u32 owner) {
    hooks_.make(slot) = {};
    const u32 row = ents_.by_slot(slot);
    ents_.fuse[row] = 0;  // DATA_HOOKED_ENTITY: nobody, as a client assumes it
    if (owner < players_.size()) players_[owner].fishing = ents_.handle(row);
}

// ...and of one that is going, by remove_shot: "remove(reason): updateOwnerInfo(null)" - its player has none out, whichever it
// had. (Not where it goes with its chunk: let_go_of_hook.)
void Game::fishing_hook_gone(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    const world::Chunk* const chunk = world_.find(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]));
    if (LIKELY(!chunk || !chunk->unloading))
        if (const u32 owner = shot_owner(slot, true); owner < players_.size()) players_[owner].fishing = 0;
    hooks_.drop(slot);
}

// FishingHook.shouldStopFishing, of the hook in `row`: its owner is dead or a spectator (canInteractWithLevel), holds no rod in
// either hand, or stands more than 32 blocks from it.
bool Game::stops_fishing(u32 row, u32 owner) const {
    if (!alive(owner) || players_[owner].spectator()) return true;
    const Inventory& inv = players_[owner].menu.inv;
    if (inv.selected_item().item() != gen::item::kFishingRod && inv.items[inv::kOffhand].item() != gen::item::kFishingRod)
        return true;
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]}, his[3] = {ents_.x[owner], ents_.y[owner], ents_.z[owner]};
    return distance2(at, his) > kLongestLine;
}

// ---------------------------------------------------------------------------- the tick

// FishingHook.tick.
void Game::tick_fishing_hook(u32 slot, u32 row) {
    using State = FishingHook::State;
    if (UNLIKELY(shot_owner(slot, true) == kNone)) {
        // Its player is in another dimension. In vanilla nothing ticks here then, but where somebody else is near (or a portal
        // was gone through: Game::ticketed) - and what does not tick stays, until its player comes back or draws it in from
        // there. Here a chunk ticks on for a while when everybody has gone: the hook does not.
        const i32 cx = chunk_of(ents_.x[row]), cz = chunk_of(ents_.z[row]);
        const world::Chunk* const chunk = world_.find(cx, cz);
        if ((!chunk || chunk->sim_refs == 0) && !ticketed(cx, cz)) {
            --shots_[slot].ticks;
            return;
        }
        // Where it does tick it is discarded: "owner.distanceToSqr(this) > 1024", by where its player is in that other level.
        // (One whose player is as near as that there is not, in vanilla: the top of this file.)
        Note note;
        note.kind = Note::kHookGone;
        note.to = Note::kWhoHas;
        note.who_hi = shots_[slot].owner_uuid.hi, note.who_lo = shots_[slot].owner_uuid.lo;
        note.hook = ents_.handle(row);
        send_note(note, {});
        return remove_shot(slot);
    }
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    float rot[2] = {ents_.yaw[row], ents_.pitch[row]};  // yRotO, xRotO
    const u32 owner = shot_owner(slot);
    shot_fired(slot);                                                                                       // (Projectile.tick)
    if (Shot& s = shots_[slot]; !s.left_owner) s.left_owner = shot_outside_owner(slot, row, owner, m.vel);  // checkLeftOwner
    if (UNLIKELY(phys::shot_base_tick(w, phys::kHook, m, movers_[slot].body) == phys::Fate::kGone)) return remove_shot(slot);
    if (owner >= players_.size() || stops_fishing(row, owner)) return remove_shot(slot);
    FishingHook* h = hooks_.find(slot);
    // (It lies on the ground every other tick: one that does is moved by nothing, which is to be off it - Entity.move. So the
    // twelve hundred in a row that would be its end do not come.)
    if (movers_[slot].body.on_ground) {
        h->life = h->life + 1;
        if (h->life >= kMostLife) return remove_shot(slot);
    } else {
        h->life = 0;
    }
    const BlockPos at{floor_int(m.pos[0]), floor_int(m.pos[1]), floor_int(m.pos[2])};
    const world::FluidState fluid = world::fluid_of(world_.block(at.x, at.y, at.z));
    const bool water = world::is_water(fluid);
    const float height = water ? world::fluid_height(world_, fluid, at.x, at.y, at.z) : 0.0f;
    const bool in_water = height > 0.0f;
    const auto stays = [&] {
        store_motion(row, m, movers_[slot].body);
        shot_took_fire(slot, began);
    };
    if (h->state == State::kFlying) {
        if (h->hooked != 0) {
            m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
            h->state = State::kHookedInEntity;
            return stays();
        }
        if (in_water) {
            m.vel[0] = m.vel[0] * 0.3, m.vel[1] = m.vel[1] * 0.2, m.vel[2] = m.vel[2] * 0.3;
            h->state = State::kBobbing;
            return stays();
        }
        // checkCollision
        phys::Flight f;
        phys::hook_look(w, m, movers_[slot].body, f);
        double where[3];
        const u32 met = hook_meets(slot, row, f, m.vel, owner, where);
        if (met != kNone || f.block.hit) {
            store_motion(row, m, movers_[slot].body);  // (what is hit finds the hook as it is by now)
            if (met != kNone)
                shot_hit_entity(slot, ents_.handle(met), where);
            else
                shot_hit_block(slot, f.block);
            if (!is_shot(slot)) return;
            // (What a block does about it may have made entities: nothing from before is good now.)
            row = ents_.by_slot(slot);
            h = hooks_.find(slot);
            m = motion_of(row);
            rot[0] = ents_.yaw[row], rot[1] = ents_.pitch[row];  // (what deflects it turns both: "projectile.yRotO += rotation")
        }
    } else if (h->state == State::kHookedInEntity) {
        if (h->hooked != 0) {
            const u32 on = in_level(ents_.resolve(h->hooked));
            // "hookedIn.isRemoved() || !hookedIn.canInteractWithLevel() || hookedIn.level().dimension() != level().dimension()"
            // (a part of a dragon is there for as long as the dragon is, dying or not)
            const bool part = h->part != kNone;
            if (on == kNone || (!part && !alive(on)) || (on < players_.size() && players_[on].spectator())) {
                h->hooked = 0, h->part = kNone, h->in_item = false;  // setHookedEntity(null)
                ents_.set_hooked(row, 0);
                h->state = State::kFlying;
            } else {
                // "setPos(hookedIn.getX(), hookedIn.getY(0.8), hookedIn.getZ())"
                const double* const his = part ? dragon_of(on).body.part[h->part] : nullptr;
                const float tall = part ? phys::kDragonPart[h->part].height : size_of(on).height;
                m.pos[0] = part ? his[0] : ents_.x[on];
                m.pos[1] = (part ? his[1] : ents_.y[on]) + static_cast<double>(tall) * 0.8;
                m.pos[2] = part ? his[2] : ents_.z[on];
            }
        }
        return stays();
    } else {
        // How far over the water it would come by what it goes up: a random part of a fifth of that is taken off its way.
        phys::hook_bobs(m, m.pos[1] + m.vel[1] - static_cast<double>(at.y) - static_cast<double>(height), random_float());
        if (h->nibble > 0 || h->until_hooked > 0)
            h->open_water = h->open_water && h->out_of_water < 10 && in_open_water([&](i32 dx, i32 dy, i32 dz) {
                                return open_water_of(world_.block(at.x + dx, at.y + dy, at.z + dz));
                            });
        else
            h->open_water = true;
        if (in_water) {
            h->out_of_water = std::max(0, h->out_of_water - 1);
            if (ents_.biting(row)) {
                // setSynchronizedRandomSeed: "random.setSeed(getUUID().getLeastSignificantBits() ^ level().getGameTime())"; and
                // "addDeltaMovement(0.0, -0.1 * (double) synchronizedRandom.nextFloat() * (double)
                // synchronizedRandom.nextFloat(), 0.0)"
                worldgen::LegacyRandom& together = h->together;
                together.set_seed(static_cast<i64>(ents_.uuid[row].lo ^ static_cast<u64>(time_)));
                const double down = -0.1 * static_cast<double>(together.next_float());
                m.vel[0] = m.vel[0] + 0.0, m.vel[2] = m.vel[2] + 0.0;
                m.vel[1] = m.vel[1] + down * static_cast<double>(together.next_float());
            }
            struct Level {
                Game& game;
                u32 row;
                BlockPos over;
                const phys::Motion& at;
                worldgen::LegacyRandom& together;
                double& down;
                float next_float() { return game.random_float(); }
                double next_double() { return game.random_double(); }
                u32 next_int(u32 bound) { return game.random_int(bound); }
                bool rains() const { return game.raining_at(over); }
                bool sees_sky() const { return game.sees_sky(over); }
                bool is_water(double x, double y, double z) const {
                    return world::fluid_type(world::fluid_of(game.world_.block(floor_int(x), floor_int(y), floor_int(z)))) ==
                           world::fluid::kWater;
                }
                void bubble(double x, double y, double z, i32 count, double xd, double yd, double zd, double speed) {
                    game.send_particles(gen::particle::kBubble, x, y, z, count, xd, yd, zd, speed);
                }
                void wake(double x, double y, double z, i32 count, double xd, double yd, double zd, double speed) {
                    game.send_particles(gen::particle::kFishing, x, y, z, count, xd, yd, zd, speed);
                }
                void splash(double x, double y, double z, i32 count, double xd, double yd, double zd, double speed) {
                    game.send_particles(gen::particle::kSplash, x, y, z, count, xd, yd, zd, speed);
                }
                void heard(float pitch) {
                    game.play_sound(gen::sound::kEntityFishingBobberSplash, gp::kEntity[entity_type::kFishingBobber].sound_source,
                                    at.pos[0], at.pos[1], at.pos[2], 0.25f, pitch);
                }
                // onSyncedDataUpdated(DATA_BITING): one that something bites goes down with it - "(double) (-0.4f *
                // Mth.nextFloat(synchronizedRandom, 0.6f, 1.0f))" - of what the last bite left, or as it was made.
                void bites(bool on) {
                    game.ents_.set_biting(row, on);
                    if (on) down = static_cast<double>(-0.4f * (together.next_float() * (1.0f - 0.6f) + 0.6f));
                }
            } level{*this, row, {at.x, at.y + 1, at.z}, m, h->together, m.vel[1]};
            catch_fish(*h, m.pos, level);
        } else {
            h->out_of_water = std::min(10, h->out_of_water + 1);
        }
    }
    phys::hook_move(w, m, movers_[slot].body, !water && h->hooked == 0, h->state == State::kFlying, began, rot);
    ents_.yaw[row] = rot[0], ents_.pitch[row] = rot[1];
    stays();
    // (The blocks it was in are told behind this: tick_entities.)
}

// ProjectileUtil.getHitResultOnMoveVector's look for who is in the way, by FishingHook.canHitEntity: whom any projectile can
// hit (shot_meets) - and an item, whoever threw that ("super.canHitEntity(entity) || entity.isAlive() && entity instanceof
// ItemEntity").
u32 Game::hook_meets(u32 slot, u32 row, const phys::Flight& f, const double velocity[3], u32 owner, double at[3]) {
    u32 found = shot_meets(slot, row, f.from, f.to, velocity, owner, at);
    if (LIKELY(item_slot_.empty())) return found;
    double nearest = found == kNone ? 1.7976931348623157e308 : distance2(f.from, at);
    const double margin = static_cast<double>(shot_margin(shots_[slot]));
    const world::Aabb area =
        world::inflated(world::expand_towards(box_of(row), velocity[0], velocity[1], velocity[2]), 1.0, 1.0, 1.0);
    const double half = static_cast<double>(phys::kItem.width / 2.0f);
    item_grid_.for_each(item_cell_of(area.min[0] - half), item_cell_of(area.min[2] - half), item_cell_of(area.max[0] + half),
                        item_cell_of(area.max[2] + half), [&](u32 item) {
                            const u32 lies = ents_.by_slot(item);
                            const world::Aabb box = box_of(lies);
                            double where[3];
                            if (!world::intersects(area, box) ||
                                !world::clip_box(world::inflated(box, margin, margin, margin), f.from, f.to, where))
                                return;
                            const double order = distance2(f.from, where);
                            if (!(order < nearest)) return;
                            nearest = order, found = lies, shots_[slot].met_part = kNone;
                            at[0] = where[0], at[1] = where[1], at[2] = where[2];
                        });
    return found;
}

// FishingHook.onHitEntity: "setHookedEntity(hitResult.getEntity())".
void Game::hook_hits_entity(u32 slot, u32 target) {
    const u32 row = ents_.by_slot(slot), part = shots_[slot].met_part;
    FishingHook& h = *hooks_.find(slot);
    h.hooked = ents_.handle(target), h.part = part;
    h.in_item = ents_.type[target] == entity_type::kItem;
    const i32 shown = static_cast<i32>(ents_.net_id(target)) + (part == kNone ? 0 : static_cast<i32>(part) + 1) + 1;
    // What the value is set to is looked up at once ("hookedIn = level().getEntity(id - 1)": onSyncedDataUpdated) - and nobody
    // has the number of a part of a dragon there: the hook is in one only when it hits it a second time, which changes no value.
    if (UNLIKELY(part != kNone) && ents_.fuse[row] != shown) h.hooked = 0, h.part = kNone;
    ents_.set_hooked(row, shown);
}

// FishingHook.onHitBlock, behind Projectile's (the block has been told): it goes no further than there.
void Game::hook_hits_block(u32 slot, const world::ClipHit& hit) {
    const u32 row = ents_.by_slot(slot);
    phys::Motion m = motion_of(row);
    phys::hook_stops_short(m, hit.at);
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
}

// ---------------------------------------------------------------------------- drawn in

// FishingHook.retrieve(rod): what it is in is pulled along; else what bites comes out of the water, and a little experience with
// it. How much the rod wears by that: three for an item, five for anybody else, one for a catch, two where the hook lay on the
// ground whatever else - and nothing where it was drawn in with nothing on it, or is gone by itself.
i32 Game::draw_in_hook(u32 pi, u32 slot, const ItemStack& rod) {
    const u32 row = ents_.by_slot(slot);
    if (stops_fishing(row, pi)) {
        remove_shot(slot);
        return 0;
    }
    const FishingHook h = *hooks_.find(slot);
    const double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    const double his[3] = {ents_.x[pi], ents_.y[pi], ents_.z[pi]};
    const double xa = his[0] - at[0], ya = his[1] - at[1], za = his[2] - at[2];
    i32 wear = 0;
    if (h.hooked != 0) {
        // pullEntity: "if (owner != null && entity.canSimulateMovement())" - what a player steers is its client's to move.
        // (A part of a dragon has a velocity that takes it nowhere.)
        const u32 on = in_level(ents_.resolve(h.hooked));
        if (on != kNone && h.part == kNone && driver_of(on) == kNone) add_delta_movement(on, xa * 0.1, ya * 0.1, za * 0.1);
        Criteria::fishing_rod_hooked(*this, pi, rod, row, on, {});  // "trigger(owner, rod, this, Collections.emptyList())"
        entity_event(row, kEventPulled);
        wear = h.in_item ? 3 : 5;
    } else if (h.nibble > 0) {
        std::vector<ItemStack> caught;
        const float luck =
            static_cast<float>(h.luck) + static_cast<float>(ents_.attrs.value(ents_.slot[pi], entity::attr::kLuck));
        roll_fishing(row, rod, at, h.open_water, luck, caught);
        Criteria::fishing_rod_hooked(*this, pi, rod, row, kNone, caught);
        for (ItemStack& stack : caught) {
            const bool fish = base::among(gen::mobs::dolphin::kFishes, stack.item());
            // "new ItemEntity(...)": taken as soon as it is there; thrown so that it comes down about where its owner is.
            spawn_item(std::move(stack), at[0], at[1], at[2], xa * 0.1,
                       ya * 0.1 + std::sqrt(std::sqrt(xa * xa + ya * ya + za * za)) * 0.08, za * 0.1, 0);
            spawn_orb(his[0], his[1] + 0.5, his[2] + 0.5, static_cast<i32>(random_int(6)) + 1);
            if (fish) award_stat(pi, stat::gen::kFishCaught);  // "if (itemStack.is(ItemTags.FISHES))"
        }
        wear = 1;
    }
    if (movers_[slot].body.on_ground) wear = 2;
    remove_shot(slot);
    return wear;
}

// "getLootTable(BuiltInLootTables.FISHING).getRandomItems(params)": what comes out of the water at `at`, by the world's sequence
// of the table (MinecraftServer.getRandomSequence: server/shared.hpp).
void Game::roll_fishing(u32 hook_row, const ItemStack& rod, const double (&at)[3], bool open_water, float luck,
                        std::vector<ItemStack>& out) {
    if (const LootTable* const other = Tables::in_place_of_row(*this, gen::loot::kFishing); UNLIKELY(other != nullptr)) {
        loot::Params given;  // ORIGIN, TOOL, THIS_ENTITY - the hook -, "withLuck(this.luck + owner.getLuck())"
        given.at(at[0], at[1], at[2]);
        given.self = hook_row, given.tool = &rod, given.luck = luck;
        return Tables::roll(*this, *other, LootDraws::kSequence, given, 0, out);
    }
    Shared::Held held(shared_);
    RandomSequence& kept = held.sequence(kSequence);
    worldgen::XoroshiroRandom random(kept.lo, kept.hi);
    loot::Context ctx{
        world::kAir,
        &rod,
        true,
        &random,
        [](void*, i32) { return world::kAir; },
        [](void* user) { return static_cast<worldgen::XoroshiroRandom*>(user)->next_float(); },
        [](void* user, u32 bound) {
            return static_cast<u32>(static_cast<worldgen::XoroshiroRandom*>(user)->next_int(static_cast<i32>(bound)));
        }};
    ctx.next_bool = [](void* user) { return static_cast<worldgen::XoroshiroRandom*>(user)->next_boolean(); };
    ctx.biome = biome_at(floor_int(at[0]), floor_int(at[1]), floor_int(at[2]));
    ctx.luck = luck;
    loot::Who hook;
    hook.type = entity_type::kFishingBobber;
    hook.open_water = open_water ? 1 : 0;
    ctx.who[0] = &hook;
    loot::Drop made[loot::kMaxDrops];
    const u32 n = loot::table_loot(ctx, gen::loot::kFishing, made);
    for (u32 i = 0; i < n; ++i) {  // LootTable.createStackSplitter
        if (made[i].item == 0) continue;
        const ItemStack stack = loot::stack_of(made[i]);
        const i32 most = static_cast<i32>(stack.max_stack());
        for (i32 left = made[i].count; left > 0; left -= most)
            out.push_back(stack.with_count(static_cast<u32>(std::min(left, most))));
    }
    kept.lo = random.lo, kept.hi = random.hi;
}

}  // namespace server
