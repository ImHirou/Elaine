// SPDX-License-Identifier: GPL-3.0-or-later
// The eye of ender that is thrown, and shows the way to a stronghold. Ports of (26.3):
//   EnderEyeItem (use, getUseDuration), EyeOfEnder (its constructors, setItem, signalTo, tick), and of
//   ServerLevel.findNearestMapStructure what it asks: the nearest of #eye_of_ender_located, which is the stronghold alone as the
//   jar has it. (Where a data pack has it hold something else, each throw is a search of its own, as a dolphin's is:
//   Game::queue_search_for. The eye is thrown when it is back.)
// (An eye that goes into a frame is server/blocks/portal_blocks.cpp's.)
//
// An eye is a Shot (server/entities/projectiles.cpp) for how it is made, kept and taken away, though its class is no
// Projectile: it is nobody's, nothing is in its way - no block, no entity -, no blow and no shot meets it, and no portal takes
// it, for it never looks at the blocks it is in (applyEffectsFromBlocks is not called). How it flies is phys/ender_eye.hpp's. It
// lives for eighty ticks and ends with the next: as the item it was, or, one time in five, broken - which is drawn as it is
// thrown. Where it was sent to, whether it survives and how long it has flown are not kept with it (addAdditionalSaveData writes
// "Item" alone): one that comes back with its chunk, as one that is summoned, goes on as it went, for eighty ticks more, and
// breaks.
//
// Where the strongholds are: 128 places that the seed alone decides, but each is a search over 3249 cells of the climate.
// Vanilla has them worked out as the world is loaded (ServerLevel's constructor: ensureStructuresGenerated), and a throw that
// comes sooner waits for that with the whole server. Here a worker finds them from this game's first loop on, one task at a time
// and a few milliseconds each (find_strongholds); after that a throw is a look at 128 places, in the tick of the click. One that
// comes sooner waits, its thrower's hand held up, and is thrown at the head of the first loop that knows (throw_waiting_eyes) -
// by who is still here and has an eye in that hand.
#include <algorithm>
#include <cmath>
#include <utility>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "phys/ender_eye.hpp"
#include "proto/tags.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr i32 kEyeLife = 80;                      // EyeOfEnder.tick: "if (life > 80 && !level().isClientSide())"
constexpr u32 kLevelEventEyeOfEnderDeath = 2003;  // LevelEvent.PARTICLES_EYE_OF_ENDER_DEATH
constexpr i32 kHeldUp = 1;                        // (start_using's ticks, which nothing counts down: Game::tick_use)
constexpr std::string_view kStructures = "minecraft:worldgen/structure", kLocated = "minecraft:eye_of_ender_located";

}  // namespace

// ---------------------------------------------------------------------------- where the strongholds are

// A worker is asked for them, of a world that has any. (Of the nether and the end the set has no biome, and a world without
// structures starts none: "if (!generateStructures) return null". A flat world is where this differs from vanilla: its default
// has villages and strongholds - FlatLevelGeneratorSettings.getDefault: STRONGHOLDS and VILLAGES among the overrides -, and an
// eye flies there; ours starts no structure in one (world/generator.hpp), so there is nothing to fly to.)
void Game::find_strongholds() {
    if (!noise_generator_ || noise_generator_->placements().ring_count() == 0) return;
    const Tags::Tag* const jars = Tags::of_the_jar().find(kStructures, kLocated);
    strongholds_.rings.wanted.assign(jars->members.begin(), jars->members.end());
    strongholds_.sought = true;
    strongholds_.began_ns = base::now_ns();
    send_strongholds();
}

void Game::send_strongholds() {
    strongholds_.out = true;
    workers_.submit({&strongholds_work, &strongholds_done, this, &strongholds_.rings, 0, 0, 0, 0}, 2);
    workers_.kick();
}

void Game::strongholds_work(base::Task& t) {
    worldgen::RingStarts& rings = *static_cast<worldgen::RingStarts*>(t.data);
    const Game& g = *static_cast<const Game*>(t.ctx);
    // (As /locate's: the clock decides how the places fall to tasks, not what they are.)
    const u64 until = base::now_ns() + 5'000'000;
    do {
        g.noise_generator_->find_ring(rings);
    } while (!rings.done && base::now_ns() < until);
}

void Game::strongholds_done(base::Task& t) {
    Game& g = *static_cast<Game*>(t.ctx);
    g.strongholds_.out = false;
    if (g.strongholds_.stopped) return;  // the server is closing
    if (!g.strongholds_.rings.done) return g.send_strongholds();
    LOG_DEBUG("The %zu places of the strongholds took %llu ms", g.strongholds_.rings.places.size(),
              static_cast<unsigned long long>((base::now_ns() - g.strongholds_.began_ns) / 1'000'000));
}

// The server is closing: what a worker has is waited for, and nothing more is sent.
void Game::stop_strongholds() {
    strongholds_.stopped = true;
    while (strongholds_.out) workers_.drain();
    strongholds_.waiting.clear(), strongholds_.looking.clear();
}

// ---------------------------------------------------------------------------- thrown

// EnderEyeItem.use: not by who looks at an end portal's frame, with its eye or without (PASS). Anybody else holds a hand up -
// "player.startUsingItem(hand)", for no time at all, which is over when the button is let go of -, and where there is a
// stronghold an eye is thrown (SUCCESS_SERVER: only the server knows, and its thrower is shown its own arm); where there is none
// that was all (CONSUME).
Game::Used Game::throw_ender_eye(u32 pi, const ItemStack& held, u32 hand) {
    if (const world::ClipHit hit = pov_hit(pi, world::ClipFluid::kNone);
        hit.hit && world::block_info_of(world_.block(hit.x, hit.y, hit.z)).kind == gen::block_kind::kEndPortalFrame)
        return Used::kPass;
    start_using(pi, hand, kHeldUp);
    const Tags::Tag* const located = tags().find(kStructures, kLocated);
    if (!located || located->members.empty()) return Used::kConsume;
    if (UNLIKELY(located->members != Tags::of_the_jar().find(kStructures, kLocated)->members)) {
        if (strongholds_.looking.size() >= Strongholds::kMostWaiting) return Used::kConsume;
        worldgen::Search search;
        search.wanted.assign(located->members.begin(), located->members.end());
        search.x = floor_int(ents_.x[pi]), search.y = floor_int(ents_.y[pi]), search.z = floor_int(ents_.z[pi]);
        search.max_radius = 100;
        const entity::Handle who = ents_.handle(pi);
        strongholds_.looking.push_back({who, static_cast<u8>(hand), 1});
        if (!queue_search_for(who, std::move(search), &eye_looked)) strongholds_.looking.pop_back();
        return Used::kConsume;
    }
    if (!strongholds_.sought) return Used::kConsume;
    if (UNLIKELY(!strongholds_known())) {
        const entity::Handle who = ents_.handle(pi);
        // Every click is an eye, as in vanilla, where each has waited and is thrown: who lets go and clicks again throws two.
        // (But a client that sends nothing else is not owed more than a stack of them.)
        std::vector<Strongholds::Waits>& waiting = strongholds_.waiting;
        const auto mine = std::find_if(waiting.begin(), waiting.end(),
                                       [&](const Strongholds::Waits& w) { return w.who == who && w.hand == hand; });
        if (mine == waiting.end())
            waiting.push_back({who, static_cast<u8>(hand), 1});
        else if (mine->times < Strongholds::kMostWaiting)
            ++mine->times;
        return Used::kConsume;
    }
    return launch_ender_eye(pi, held, hand, nullptr);
}

// ...and a search of a throw's own is back.
void Game::eye_looked(Game& g, entity::Handle who, const worldgen::Search& search) {
    std::vector<Strongholds::Waits>& looking = g.strongholds_.looking;
    const auto its = std::ranges::find(looking, who, &Strongholds::Waits::who);
    if (its == looking.end()) return;
    const u32 hand = its->hand;
    looking.erase(its);
    if (search.found) g.throw_waiting_eye(who, hand, search.at);
}

// ...and those who clicked before the strongholds were known: thrown as if they had clicked now.
void Game::throw_waiting_eyes() {
    for (Strongholds::Waits& w : std::exchange(strongholds_.waiting, {}))
        for (; w.times != 0; --w.times) throw_waiting_eye(w.who, w.hand, nullptr);
}

void Game::throw_waiting_eye(entity::Handle who, u32 hand, const i32* to) {
    const u32 pi = ents_.resolve(who);
    if (pi == kNone || pi >= players_.size() || dead_or_dying(pi) || players_[pi].spectator()) return;
    const Inventory& inv = players_[pi].menu.inv;
    const ItemStack held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    if (held.info().kind != gen::item_kind::kEnderEye || launch_ender_eye(pi, held, hand, to) != Used::kSuccessServer) return;
    swing_for_use(pi, hand, held.interact_swing(), true);
    dirty_[pi] |= kEquipDirty;
}

// The rest of `use`: "new EyeOfEnder(level, player.getX(), player.getY(0.5), player.getZ())", of one of the stack (setItem), on
// its way to the nearest (signalTo); heard, and one less in the hand.
// `to`: there; null: to the nearest of the strongholds.
Game::Used Game::launch_ender_eye(u32 pi, const ItemStack& held, u32 hand, const i32* to) {
    // "findNearestMapStructure(StructureTags.EYE_OF_ENDER_LOCATED, player.blockPosition(), 100, false)" - the hundred is of the
    // sets that are spread: a ring's place is found however far off it is.
    const double pos[3] = {ents_.x[pi], ents_.y[pi] + static_cast<double>(size_of(pi).height) * 0.5, ents_.z[pi]};
    i32 nearest[3];
    if (to)
        std::copy_n(to, 3, nearest);
    else if (!strongholds_.rings.nearest(floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi]), nearest))
        return Used::kConsume;
    if (UNLIKELY(ents_.full())) return Used::kConsume;
    // Mth.createInsecureUUID
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const double still[3] = {0, 0, 0};
    const u32 slot = add_shot(entity_type::kEyeOfEnder, uuid, pos[0], pos[1], pos[2], still, 0, 0, held.with_count(1), kNone);
    Shot& s = shots_[slot];
    // "eyeOfEnder.signalTo(Vec3.atLowerCornerOf(nearestMapFeature))"
    const double there[3] = {static_cast<double>(nearest[0]), static_cast<double>(nearest[1]), static_cast<double>(nearest[2])};
    phys::ender_eye_target(pos, there, s.steer);
    s.has_target = true;
    s.life = 0;
    s.survives = random_int(5) > 0;  // "surviveAfterDeath = random.nextInt(5) > 0"
    // "level.gameEvent(PROJECTILE_SHOOT, eyeOfEnder.position(), GameEvent.Context.of(player))": as it is thrown and by who threw
    // it. (Of its own it says nothing as it flies: it is no Projectile.)
    game_event(events::kProjectileShoot, pos[0], pos[1], pos[2], pi);
    Criteria::used_ender_eye(*this, pi, {nearest[0], nearest[1], nearest[2]});
    // "float pitch = Mth.lerp(level.getRandom().nextFloat(), 0.33f, 0.5f)"
    play_sound(gen::sound::kEntityEnderEyeLaunch, cb::Sound::kSourceNeutral, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f,
               0.33f + random_float() * (0.5f - 0.33f));
    consume(pi, hand);
    award_stat(pi, stat::used(gen::item::kEnderEye));
    // The last of its stack: LivingEntity.useItem is that stack, which is air now, and the hand stays up with nothing in it for
    // as long as that is so (updatingUsingItem: "ItemStack.isSameItem(getItemInHand(getUsedItemHand()), useItem)").
    Player& p = players_[pi];
    if (p.use.remaining > 0 && p.use.hand == hand && p.use.item == gen::item::kEnderEye &&
        (hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand]).empty())
        p.use.item = 0;
    return Used::kSuccessServer;
}

// ---------------------------------------------------------------------------- its flight

// EyeOfEnder.tick: Entity.tick first - the fluids it is in, whose currents carry it, its fire, out of the world -, then on by
// what it moves by, that made anew for the place it comes to; and with the eighty-first of them it is over.
void Game::tick_ender_eye(u32 slot, u32 row) {
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::Body& body = movers_[slot].body;
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (UNLIKELY(phys::still_tick(w, body_of_shot(kShotEye), m, body) == phys::Fate::kGone)) return remove_shot(slot);
    if (UNLIKELY(!in_portal_.empty()) && by_portal(slot, false)) return;  // (Entity.handlePortal: its cooldown)
    Shot& s = shots_[slot];
    // "Vec3 newPosition = position().add(getDeltaMovement())": by what it moved by until now.
    for (u32 a = 0; a < 3; ++a) m.pos[a] = m.pos[a] + m.vel[a];
    if (LIKELY(s.has_target)) phys::ender_eye_steer(m.vel, m.pos, s.steer);
    store_motion(row, m, body);
    shot_took_fire(slot, began);
    s.life = s.life + 1;
    if (LIKELY(s.life <= kEyeLife)) return;
    // "playSound(SoundEvents.ENDER_EYE_DEATH, 1.0f, 1.0f); discard(); if (surviveAfterDeath) addFreshEntity(new ItemEntity(...,
    // getItem())); else levelEvent(2003, blockPosition(), 0)"
    row = ents_.by_slot(slot);
    if (!silent(row))
        play_sound(gen::sound::kEntityEnderEyeDeath, cb::Sound::kSourceNeutral, m.pos[0], m.pos[1], m.pos[2], 1.0f, 1.0f);
    const bool survives = s.survives;
    ItemStack stack = ents_.item[row];
    remove_shot(slot);
    if (survives)
        spawn_item(std::move(stack), m.pos[0], m.pos[1], m.pos[2], 0, 0);
    else
        level_event(kLevelEventEyeOfEnderDeath, {floor_int(m.pos[0]), floor_int(m.pos[1]), floor_int(m.pos[2])}, 0);
}

}  // namespace server
