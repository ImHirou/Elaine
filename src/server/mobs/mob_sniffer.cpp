// SPDX-License-Identifier: GPL-3.0-or-later
// The sniffer (net.minecraft.world.entity.animal.sniffer.Sniffer, SnifferAi, 26.3): an animal whose day is its
// Brain's - it scents, it sniffs, it walks with its nose down to a place it can dig at, lies down there and digs, and
// gives a seed of an old flower. Its brain's rows are generated (gen_brains.BRAINS) and half of their kinds are every
// animal's (server/mobs/behaviors_core.cpp); what is its class's own is here, each function named for the method it
// follows:
//   Sniffer.transitionTo, onScentingStart, onDiggingStart    its seven states, with their sounds and its two sizes
//   Sniffer.canSniff, canDig, calculateDigPosition           what it asks before it does any of it
//   Sniffer.storeExploredPosition                            the last twenty-one blocks it stood on as it got up: in none of
//                                                            them does it dig
//   SnifferAi.Digging ... Sniffing, resetSniffing, SnifferAi$1..$3   the inner classes, and the one-liners among them
//   Sniffer.dropSeed                                         the hundred and twentieth tick of its digging
//   Sniffer.spawnChildFromBreeding, playEatingSound          an egg to carry off, and its meals
// (its jump: phys::Steer::pushes_off; water, while it searches for a path: Game::self_of)
//
// Its tag says nothing of what it is doing, as in vanilla: not its state, and not that it digs (SNIFFER_DIGGING has no
// codec). What is kept is what its Brain keeps - that it panics, how long it is not tempted again, those blocks, and how
// long it does not sniff.
//
// What is NOT here:
//   * the particles and the sound of digging, and the sound of searching: a client's own, off the state it is shown
//     (emitDiggingParticles, playSearchingSound) - as is what event 63 starts;
//   * leashes, of which it takes four, and what it could sit in: canSniff asks isLeashed() and isPassenger(), canDig
//     isPassenger() alone - nothing is led here, and nothing rides.
#include <algorithm>
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "phys/mth.hpp"
#include "server/items/loot.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;
namespace it = proto::gen::item;
namespace sniffer = entity::sniffer;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kSeedAfter = 120;         // onDiggingStart: "tickCount + 120"
constexpr i64 kSniffCooldown = 9600;    // SnifferAi.Digging.stop: SNIFF_COOLDOWN's time to live
constexpr double kBorder = 29999984.0;  // WorldBorder, of which this server has the one it is made as (portals.cpp)

// Behavior.timedOut, asked by a stop: its state is behind the tick its row runs until.
ALWAYS_INLINE bool timed_out(const Game::MobTick& t, const void* state) {
    return t.env.game_time > (static_cast<const ai::RunState*>(state) - 1)->end;
}

// Sniffer.getHeadBlock: the block two blocks and a quarter ahead of it - the way its body faces, and the less of them
// the more it looks up or down - and a fifth of a block over its feet.
BlockPos head_block(double x, double y, double z, float pitch, float yaw) {
    double forward[3];
    phys::direction_from_rotation(pitch, yaw, forward);
    return {floor_int(x + forward[0] * 2.25), floor_int(y + 0.20000000298023224), floor_int(z + forward[2] * 2.25)};
}

}  // namespace

// ---------------------------------------------------------------------------- its states

// Sniffer.transitionTo. Of a state that is another (onSyncedDataUpdated) "refreshDimensions()": a sniffer that lies
// down to dig is lower, and one that gets up is where it fits (Entity.fudgePositionAfterSizeChange).
void Game::sniffer_to(u32 row, u8 state) {
    switch (state) {
        case sniffer::kFeelingHappy: mob_play_sound(row, gen::sound::kEntitySnifferHappy, 1.0f, 1.0f); break;
        case sniffer::kSniffing: mob_play_sound(row, gen::sound::kEntitySnifferSniffing, 1.0f, 1.0f); break;
        case sniffer::kRising: mob_play_sound(row, gen::sound::kEntitySnifferDiggingStop, 1.0f, 1.0f); break;
        default: break;
    }
    if (ents_.state(row) != state) {
        const u32 slot = ents_.slot[row];
        const PoseSize before = size_of_ageable(row);
        ents_.set_state(row, state, ed::sniffer::kState);
        const PoseSize now = size_of_ageable(row);
        if ((now.width > before.width || now.height > before.height) && slot < movers_.size() && !movers_[slot].body.first_tick)
            grown(row, before);
        wake(slot);
    }
    if (state == sniffer::kScenting) {  // onScentingStart
        const entity::Cold* cold = ents_.cold(row);
        mob_play_sound(row, gen::sound::kEntitySnifferScenting, 1.0f, cold && is_small(row, *cold) ? 1.3f : 1.0f);
    } else if (state == sniffer::kDigging) {  // onDiggingStart
        const i32 at = java_add(tick_count(row), kSeedAfter);
        if (entity::Cold& cold = ents_.make_cold(row); cold.drop_seed_at != at) {
            cold.drop_seed_at = at;
            ents_.dirty[row] |= 1u << ed::sniffer::kDropSeedAtTick;
        }
        entity_event(row, 63);
    }
}

// ...in its own tick: what the rest of the tick reads of its body is what it is now.
void Behaviors::sniffer_to(T& t, u8 state) {
    t.g.sniffer_to(t.row, state);
    const PoseSize size = t.g.size_of_ageable(t.row);
    t.self.width = size.width, t.self.height = size.height, t.self.eye_height = size.eyes;
    t.self.x = t.g.ents_.x[t.row], t.self.y = t.g.ents_.y[t.row], t.self.z = t.g.ents_.z[t.row];
    t.self.who.bottom = t.self.y;
}

// Sniffer.tick, before the rest of it: while it digs, dropSeed - what the table of its digging gives lies at the
// block its head is at, and it is heard. False: it is gone.
bool Game::sniffer_before(u32 slot, u32& row) {
    if (LIKELY(ents_.state(row) != sniffer::kDigging)) return true;
    // emitDiggingParticles: "if (tickCount % 10 == 0) gameEvent(ENTITY_ACTION, getHeadBlock(), Context.of(this))"
    if (UNLIKELY(listeners_.any()) && tick_count(row) % 10 == 0)
        game_event(events::kEntityAction, head_block(ents_.x[row], ents_.y[row], ents_.z[row], ents_.pitch[row], ents_.yaw[row]),
                   row);
    if (ents_.cold(row)->drop_seed_at != tick_count(row)) return true;
    const BlockPos head = head_block(ents_.x[row], ents_.y[row], ents_.z[row], ents_.pitch[row], ents_.yaw[row]);
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = mob_loot(row, gen::loot::kSnifferDigging, nullptr, drops);  // dropFromGiftLootTable
    for (u32 i = 0; i < n; ++i) {
        if (drops[i].count <= 0) continue;
        const ItemStack stack = loot::stack_of(drops[i]);
        spawn_item(stack.with_count(static_cast<u32>(drops[i].count)), static_cast<double>(head.x), static_cast<double>(head.y),
                   static_cast<double>(head.z), 10);
    }
    if (UNLIKELY((row = ents_.by_slot(slot)) == kNone)) return false;
    mob_play_sound(row, gen::sound::kEntitySnifferDropSeed, 1.0f, 1.0f);
    return true;
}

// ---------------------------------------------------------------------------- what it asks of itself

// Sniffer.canSniff
bool Behaviors::sniffer_can_sniff(T& t) {
    return !ai::has_memory(*t.brain, *t.def, mobs::kMemoryTemptingPlayer) && !t.g.panicking(t.row) && !t.self.in_water &&
           !t.g.in_love(t.row) && t.self.on_ground;
}

// Sniffer.canDig(): it stands undisturbed, is grown, and can dig in the block under its nose.
bool Behaviors::sniffer_can_dig(T& t) {
    if (t.g.panicking(t.row) || ai::has_memory(*t.brain, *t.def, mobs::kMemoryTemptingPlayer) || is_baby(t.g, t.row) ||
        t.self.in_water || !t.self.on_ground)
        return false;
    BlockPos at = head_block(t.self.x, t.self.y, t.self.z, t.self.pitch, t.self.yaw);
    --at.y;
    return sniffer_can_dig(t, at);
}

// Sniffer.canDig(position): a block of #sniffer_diggable_block, none of those it remembers, and a path leads to
// within a block of it. (The path is asked for as vanilla asks: the navigation goes on from it - ai::nav_create_path.)
bool Behaviors::sniffer_can_dig(T& t, BlockPos pos) {
    const u32 block = world::block_of(t.env.blocks.block(pos.x, pos.y, pos.z));
    if (!std::binary_search(std::begin(mobs::kSnifferDiggable), std::end(mobs::kSnifferDiggable), block)) return false;
    const ai::Place here{{pos.x, pos.y, pos.z}, t.g.dimension_};
    for (const ai::Place& explored : ai::places_of(*t.brain, *t.def, mobs::kMemorySnifferExploredPositions))
        if (explored == here) return false;
    ai::Path* path = ai::nav_create_path(t.mind, t.self, t.env, pos, 1);
    const bool reached = path && path->reached;  // Path.canReach
    if (path && path != t.mind.nav.path) t.env.pool.drop(path);
    return reached;
}

// Sniffer.calculateDigPosition: of five places on land, each looked for further off than the one before, the first
// whose ground it can dig in. (A stream: the next place is drawn when the one before it is refused.)
bool Behaviors::sniffer_dig_position(T& t, BlockPos& out) {
    for (i32 i = 0; i < 5; ++i) {
        double at[3];
        if (!ai::land_random_pos(Goals::pos_ask(t), 10 + 2 * i, 3, at)) continue;
        const BlockPos pos{floor_int(at[0]), floor_int(at[1]) - 1, floor_int(at[2])};
        const double x = static_cast<double>(pos.x), z = static_cast<double>(pos.z);
        if (!(x >= -kBorder && x < kBorder && z >= -kBorder && z < kBorder)) continue;  // WorldBorder.isWithinBounds
        if (!sniffer_can_dig(t, pos)) continue;
        out = pos;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------- SnifferAi's own behaviours

// SnifferAi.resetSniffing
void Behaviors::sniffer_reset(T& t) {
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySnifferDigging);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySnifferSniffingTarget);
    sniffer_to(t, sniffer::kIdling);
}

// "canStillUse(...) { return true; }": until its time is up.
bool Behaviors::sniffer_goes_on(T&, const Row&, void*) { return true; }

// SnifferAi$1, $2, $3: "resetSniffing(body); super.start(level, body, timestamp)" - of an AnimalPanic, an
// AnimalMakeLove and a FollowTemptation (which has no start of its own).
void Behaviors::sniffer_panic_start(T& t, const Row& row, void* state) {
    sniffer_reset(t);
    panic_start(t, row, state);
}
void Behaviors::sniffer_love_start(T& t, const Row& row, void* state) {
    sniffer_reset(t);
    make_love_start(t, row, state);
}
void Behaviors::sniffer_tempt_start(T& t, const Row&, void*) { sniffer_reset(t); }

// SnifferAi.Scenting
bool Behaviors::scenting_can_start(T& t, const Row&, void*) {
    return !ai::has_memory(*t.brain, *t.def, mobs::kMemoryTemptingPlayer);
}
void Behaviors::scenting_start(T& t, const Row&, void*) { sniffer_to(t, sniffer::kScenting); }
void Behaviors::scenting_stop(T& t, const Row&, void*) { sniffer_to(t, sniffer::kIdling); }

// SnifferAi.Sniffing: it breathes in; when it was let to do so for all of its time, it may have smelt a place to dig at -
// and that is where it walks.
bool Behaviors::sniffing_can_start(T& t, const Row&, void*) { return !is_baby(t.g, t.row) && sniffer_can_sniff(t); }
void Behaviors::sniffing_start(T& t, const Row&, void*) { sniffer_to(t, sniffer::kSniffing); }
bool Behaviors::sniffing_can_still_use(T& t, const Row&, void*) { return sniffer_can_sniff(t); }
void Behaviors::sniffing_stop(T& t, const Row&, void* state) {
    const bool finished = timed_out(t, state);
    sniffer_to(t, sniffer::kIdling);
    BlockPos pos;
    if (!finished || !sniffer_dig_position(t, pos)) return;
    if (ai::Memory* m = ai::set_memory(*t.brain, *t.def, mobs::kMemorySnifferSniffingTarget)) m->v.pos = pos;
    set_walk_target(t, block_tracker(pos), 1.25f, 0);
}

// SnifferAi.Searching: its nose is down for as long as it walks to what it smelt. However it ends - it is there, or its
// time is up, or it walks elsewhere - it digs where it stands if it can. (Its state stays as it is, as vanilla leaves it: the
// next behaviour that starts sets another.)
bool Behaviors::searching_can_start(T& t, const Row&, void*) { return sniffer_can_sniff(t); }
void Behaviors::searching_start(T& t, const Row&, void*) { sniffer_to(t, sniffer::kSearching); }
bool Behaviors::searching_can_still_use(T& t, const Row&, void*) {
    if (!sniffer_can_sniff(t)) {
        sniffer_to(t, sniffer::kIdling);
        return false;
    }
    ai::Memory* walk = ai::memory_of(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    const ai::Memory* smelt = ai::memory_of(*t.brain, *t.def, mobs::kMemorySnifferSniffingTarget);
    if (!walk || !smelt) return false;
    const BlockPos to = current_block(t.g, walk->v.walk.target);  // "target.getTarget().currentBlockPosition()"
    return to == smelt->v.pos;
}
void Behaviors::searching_stop(T& t, const Row&, void*) {
    if (sniffer_can_dig(t) && sniffer_can_sniff(t)) ai::set_flag(*t.brain, *t.def, mobs::kMemorySnifferDigging, true);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySnifferSniffingTarget);
}

// SnifferAi.Digging: dug to its end, it does not sniff again for eight minutes - which is also what tells that it is to
// get up (FinishedDigging); disturbed, it is as if it had never smelt anything.
bool Behaviors::digging_can_start(T& t, const Row&, void*) { return sniffer_can_sniff(t); }
void Behaviors::digging_start(T& t, const Row&, void*) { sniffer_to(t, sniffer::kDigging); }
bool Behaviors::digging_can_still_use(T& t, const Row&, void*) {
    return ai::has_memory(*t.brain, *t.def, mobs::kMemorySnifferDigging) && sniffer_can_dig(t) && !t.g.in_love(t.row);
}
void Behaviors::digging_stop(T& t, const Row&, void* state) {
    if (timed_out(t, state))
        ai::set_memory(*t.brain, *t.def, mobs::kMemorySniffCooldown, kSniffCooldown);  // (Unit.INSTANCE: no value but that)
    else
        sniffer_reset(t);
}

// SnifferAi.FinishedDigging: it gets up, and remembers the block it stands on (Entity.getOnPos) as dug at.
void Behaviors::rising_start(T& t, const Row&, void*) { sniffer_to(t, sniffer::kRising); }
bool Behaviors::rising_can_still_use(T& t, const Row&, void*) {
    return ai::has_memory(*t.brain, *t.def, mobs::kMemorySnifferDigging);
}
void Behaviors::rising_stop(T& t, const Row&, void* state) {
    const bool finished = timed_out(t, state);
    sniffer_to(t, sniffer::kIdling);
    if (finished) {  // onDiggingComplete: "storeExploredPosition(getOnPos())" - "getOnPos(1.0E-5f)"
        const phys::Body& body = t.g.movers_[t.slot].body;
        ai::Place on{{floor_int(t.self.x), floor_int(t.self.y - static_cast<double>(1.0e-5f)), floor_int(t.self.z)},
                     t.g.dimension_};
        if (body.has_support) on.pos[0] = body.support[0], on.pos[1] = body.support[1], on.pos[2] = body.support[2];
        ai::remember_place(*t.brain, *t.def, mobs::kMemorySnifferExploredPositions, on);
    }
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySnifferDigging);
    ai::set_flag(*t.brain, *t.def, mobs::kMemorySnifferHappy, true);
}

// SnifferAi.FeelingHappy
void Behaviors::happy_start(T& t, const Row&, void*) { sniffer_to(t, sniffer::kFeelingHappy); }
void Behaviors::happy_stop(T& t, const Row&, void*) {
    sniffer_to(t, sniffer::kIdling);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySnifferHappy);
}

// ---------------------------------------------------------------------------- its step, its egg, its meals

// Sniffer's constructor: "getNavigation().setCanFloat(true)".
void Game::sniffer_made(ai::Mind& m) {
    m.nav.can_float = true;
    m.steer.floats = true;
}

// customServerAiStep, behind "getBrain().tick(level, this)": SnifferAi.updateActivity. (And what its jump of this tick asks
// of its MoveControl: Sniffer.jumpFromGround.)
void Game::sniffer_step(MobTick& t) {
    ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
    t.mind.steer.pushes_off = t.mind.speed_modifier > 0.0;
}

// Sniffer.spawnChildFromBreeding, behind finalizeSpawnChildFromBreeding (Game::breed): no young one but an egg, as an item
// where it stands. (Vanilla makes the item first and lets it into the level last: what is drawn for its throw is drawn
// here behind the points and the sound's pitch.)
void Game::sniffer_lays(u32 row) {
    const float pitch = (random_float() - random_float()) * 0.2f + 0.5f;
    mob_play_sound(row, gen::sound::kBlockSnifferEggPlop, 1.0f, pitch);
    spawn_item(ItemStack(it::kSnifferEgg, 1), ents_.x[row], ents_.y[row], ents_.z[row], 10);
}

// Sniffer.playEatingSound: "level().playSound(null, this, SNIFFER_EAT, NEUTRAL, 1.0f, Mth.randomBetween(random, 0.8f, 1.2f))" -
// of a silent one too. It is heard twice of a meal: Animal.mobInteract plays it as every animal's, and Sniffer.mobInteract once
// more behind that.
void Game::sniffer_eats(u32 row) {
    for (u32 i = 0; i < 2; ++i) {
        const float pitch = random_float() * (1.2f - 0.8f) + 0.8f;
        entity_sound(ents_.slot[row], gen::sound::kEntitySnifferEat, cb::Sound::kSourceNeutral, 1.0f, pitch);
    }
}

}  // namespace server
