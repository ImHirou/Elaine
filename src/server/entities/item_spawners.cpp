// SPDX-License-Identifier: GPL-3.0-or-later
// What an ominous trial spawner hangs over those who fight it (server/blocks/trial_spawners.cpp): OminousItemSpawner (26.3) - a
// stack that is seen for three to six seconds, is heard shortly before its time, and falls: an arrow, a potion, a fire charge as
// what they are in flight, straight down, anything else as an item.
//
// It is a row of the entity table with its stack in it (what an item entity's column is), and an ItemSpawner (item_spawners_)
// with when it lets go. It goes nowhere, and has its turn among the entities that tick, as a cloud does
// (server/entities/clouds.cpp).
//
// Not here: the particles, which are its clients'.
#include <algorithm>

#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/records/scores.hpp"
#include "server/redstone/dispense.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

constexpr i64 kHeardBefore = 36;        // TICKS_BEFORE_ABOUT_TO_SPAWN_SOUND
constexpr u32 kEventSpawnItem = 3021;   // LevelEvent.PARTICLES_TRIAL_SPAWNER_SPAWN_ITEM

}  // namespace

// "new OminousItemSpawner(type, level)" and Level.addFreshEntity. Returns its slot.
u32 Game::add_item_spawner(Uuid uuid, double x, double y, double z, float yaw, float pitch) {
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(entity_type::kOminousItemSpawner, false, uuid, x, y, z, yaw, pitch, moved);
    const u32 slot = ents_.slot[row];
    if (slot >= item_spawner_of_slot_.size()) item_spawner_of_slot_.resize(std::max<usize>(ents_.slot_count(), slot + 1), kNone);
    item_spawner_of_slot_[slot] = static_cast<u32>(item_spawners_.size());
    item_spawners_.push_back({slot, 0});
    start_ticking(slot, gp::kMoverItemSpawner);
    return slot;
}

// OminousItemSpawner.create, snapTo and addFreshEntity: `after` its ticks it lets go of `stack`.
void Game::spawn_item_spawner(double x, double y, double z, const ItemStack& stack, i32 after) {
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    load_item_spawner(add_item_spawner(uuid, x, y, z, 0.0f, 0.0f), {stack, static_cast<i64>(after)});
}

// Entity.discard.
void Game::remove_item_spawner(u32 slot, bool told) {
    if (!told) Scores::gone(*this, ents_.by_slot(slot));
    DCHECK(is_item_spawner(slot));
    const u32 at = item_spawner_of_slot_[slot];
    item_spawners_[at] = item_spawners_.back();
    item_spawner_of_slot_[item_spawners_[at].slot] = at;
    item_spawners_.pop_back();
    item_spawner_of_slot_[slot] = kNone;
    stop_ticking(slot);
    entity::Store::Moves moved;
    tracker_.despawn(ents_.by_slot(slot), out_.data(), moved);
}

// ---------------------------------------------------------------------------- what is kept of one

// readAdditionalSaveData. False: a stack this server does not read.
bool Game::read_item_spawner_tag(nbt::Tag tag, ItemSpawnerTag& out, std::string& why) {
    if (const nbt::Tag item = tag.get("item"); item.type == nbt::kCompound) {
        const item::Verdict v = item::stack_from_nbt(item, out.stack, true);
        if (v == item::Verdict::kUnsupported) {
            why = "Items with components this server does not read";
            return false;
        }
        if (v != item::Verdict::kOk) out.stack = {};
    }
    out.after = long_or(tag, "spawn_item_after_ticks", 0);
    return true;
}
void Game::load_item_spawner(u32 slot, ItemSpawnerTag&& tag) {
    item_spawners_[item_spawner_of_slot_[slot]].after = tag.after;
    ents_.set_item(ents_.by_slot(slot), std::move(tag.stack));
}
// addAdditionalSaveData
void Game::write_item_spawner_tag(u32 slot, nbt::Writer& w) const {
    if (const ItemStack& stack = ents_.item[ents_.by_slot(slot)]; !stack.empty()) {
        w.begin_compound("item");
        item::stack_to_nbt(stack, w);
        w.end_compound();
    }
    w.put_long("spawn_item_after_ticks", item_spawners_[item_spawner_of_slot_[slot]].after);
}

// ---------------------------------------------------------------------------- its tick

// OminousItemSpawner.tick: Entity.baseTick - it never moves, so it is in no portal and in no block that asks -, then tickServer.
void Game::tick_item_spawner(u32 slot, u32 row) {
    const i64 age = static_cast<i32>(tick_count_in_turn(slot));  // tickCount: of the time it is here, not saved
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::Body& body = movers_[slot].body;
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (UNLIKELY(phys::still_tick(w, phys::kItemSpawner, m, body) == phys::Fate::kGone)) return remove_item_spawner(slot);
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    took_fire(row, body, began, false);

    const i64 after = item_spawners_[item_spawner_of_slot_[slot]].after;
    const BlockPos at{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    if (UNLIKELY(age == java_sub(after, kHeardBefore)))
        play_sound(gen::sound::kBlockTrialSpawnerAboutToSpawnItem, cb::Sound::kSourceNeutral, at.x + 0.5, at.y + 0.5, at.z + 0.5,
                   1.0f, 1.0f);
    if (LIKELY(age < after)) return;
    item_spawner_lets_go(slot, at);
    game_event_of(events::kEntityDie, ents_.by_slot(slot));  // kill
    remove_item_spawner(slot);
}

// spawnItem, spawnProjectile: what flies is shot straight down - whose it is, is this, which is gone with it: nobody's to take
// (AbstractArrow.setOwner: "case OminousItemSpawner -> Pickup.DISALLOWED"), nobody's to answer for.
void Game::item_spawner_lets_go(u32 slot, BlockPos at) {
    const u32 row = ents_.by_slot(slot);
    const ItemStack stack = ents_.item[row];
    if (stack.empty() || ents_.full()) return;
    const double from[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    const double down[3] = {0.0, -1.0, 0.0};
    const Uuid its_own = ents_.uuid[row];
    // Shot as a dispenser shoots it, and heard as that says, where it says anything (dispenseConfig.sound().ifPresent).
    u32 shot = kNone;
    if (shot_as(stack.item())) {
        ShotBy by;
        shot_by(stack, by);
        const bool own = static_cast<bool>(by.written);
        if (own || by.row.sound != gen::dispense::kNoSound) {
            const packs::Draws draws = provider_draws();
            const float volume = dispense_drawn(by.row.volume, draws), pitch = dispense_drawn(by.row.pitch, draws);
            constexpr u32 kSource = cb::Sound::kSourceNeutral;
            if (own)
                play_sound(by.written, kNone, kSource, from[0], from[1], from[2], volume, pitch);
            else
                play_sound(by.row.sound, kSource, from[0], from[1], from[2], volume, pitch);
        }
        shot = shoot_stack(from, down, stack, by.row.power, by.row.uncertainty, kPickupDisallowed);
    }
    u32 made = shot;
    if (shot == kNone) {  // "new ItemEntity(level, getX(), getY(), getZ(), item)": whoever stands there has it at once
        const double vx = random_double() * 0.2 - 0.1, vz = random_double() * 0.2 - 0.1;
        made = spawn_item(stack, from[0], from[1], from[2], vx, 0.2, vz, 0);
    } else {
        shots_[shot].has_owner = true;  // (EntityReference.of(this): a UUID nobody has from now on)
        shots_[shot].owner_uuid = its_own;
    }
    level_event(kEventSpawnItem, at, 1);
    game_event(events::kEntityPlace, from[0], from[1], from[2], made == kNone ? kNone : ents_.by_slot(made));
}

}  // namespace server
