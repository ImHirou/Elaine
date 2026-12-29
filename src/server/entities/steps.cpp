// SPDX-License-Identifier: GPL-3.0-or-later
// What is heard of an entity as it walks and swims, and of its fire as it goes out.
//
// Entity.move ends with applyMovementEmissionAndPlaySound: the way it went is added up, and every so far a step is
// due. That sum, and which block the step is on, is physics' (phys::move, its step_due): it reads what the move has
// read already, and is an addition and a comparison for whatever moves, and nothing for what lies still. Here is the
// rare rest of it - the sound - by the generated row of the type (gen::steps::kRows, tools/mcgen/gen_steps.py):
//   Entity.walkingStepSound, playStepSound and getStepSound of every class that has its own, AbstractHorse's,
//   playAmethystStepSound, waterSwimSound, playSwimSound and getSwimSound, doWaterSplashEffect
//   Player.playStepSound, with getPrimaryStepSoundBlockPos, playCombinationStepSounds and playMuffledStepSound
//
// A player's are the others': "level().playSound(this, ...)" (Player.playSound) leaves out the one who makes them, whose
// client has made them for itself (LocalPlayer.playSound) - and no client makes anybody else's (a RemotePlayer's move is
// not its own to judge). Its step is taken either by a packet of its client's, in the middle of reading it, or by
// the travel its body has by itself on a server (phys::OwnWay), in its tick.
//
// What differs from vanilla: one player is heard eight times in a tick of the server at the most (may_be_heard).
//
// The tick is the entity's, so the sound leaves behind the movement the tracker told of the tick before and ahead of
// what it will tell of this one, as in vanilla (ServerLevel.tick: the chunk source's tick, then the entities').
//
// Each of them is a game event as well - STEP, SWIM, SPLASH; and of a move, that it came down, bounced or flapped (tell_move) -,
// told to whoever listens (server/game_events.cpp) whether anybody hears the sound or not.
//
// Left out: the frost of an item and of what flies, which nobody counts here (Entity.setTicksFrozen), and so its hiss as a fire
// ends it.
#include <algorithm>
#include <cmath>

#include "server/game.hpp"
#include "world/block_sounds.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_STEPS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace gp = proto::gen::physics;
namespace mobs = proto::gen::mobs;
namespace steps = proto::gen::steps;

// What a move did that is a game event (Body::happened), posted where it is now, and taken: Entity.checkFallDamage ("gameEvent(
// HIT_GROUND, position, Context.of(this, <the state it stands on>))"), restituteMovementAfterCollisions, processFlappingMovement.
void Game::tell_move(u32 row, phys::Body& b) {
    const u8 happened = b.happened;
    b.happened = 0;
    // Parrot.onFlap: "playSound(SoundEvents.PARROT_FLY, 0.15f, 1.0f)", before it is told of (Entity.playSound: "if
    // (!isSilent())").
    if (UNLIKELY(happened & phys::kFlapped) && ents_.type[row] == entity_type::kParrot)
        if (const entity::Cold* cold = ents_.cold(row); !cold || !(cold->bits & entity::cold::kSilent))
            play_sound_near(gen::sound::kEntityParrotFly, gp::kEntity[entity_type::kParrot].sound_source, ents_.x[row],
                            ents_.y[row], ents_.z[row], 0.15f, 1.0f);
    if (LIKELY(!listeners_.any())) return;
    // (Its move's own first: that it came down is asked behind what the blocks do to it.)
    if (happened & phys::kBounced) game_event_of(events::kBounce, row);
    if (happened & phys::kFlapped) game_event_of(events::kFlap, row);
    if (happened & phys::kHitGround) game_event(events::kHitGround, ents_.x[row], ents_.y[row], ents_.z[row], row, b.fell_on);
}

// ...and its step, or its stroke in water: "gameEvent(STEP, position(), Context.of(this, <the state a hair below its feet>))".
void Game::tell_step(u32 row, const phys::Body& b, u8 heard, double x, double y, double z) {
    if (heard == phys::kHeardSwim)
        game_event(events::kSwim, x, y, z, row);
    else if (b.step_from != phys::Body::kNoStep)
        game_event(events::kStep, x, y, z, row, b.step_from);
}

// Block.stepOn of a block that is told who stands on it: redstone ore lights up (server/blocks/clicked.cpp), a turtle's egg may
// break (server/blocks/eggs.cpp) - neither under who goes carefully (Entity.isSteppingCarefully) -, a sensor and a shrieker hear
// it (server/blocks/sculk_sensors.cpp), and brittle ice cracks (server/blocks/ice.cpp).
void Game::stepped_on(u32 row, BlockPos at, bool carefully) {
    const BlockState on = state_for_client(at);
    switch (world::block_info_of(on).kind) {
        case gen::block_kind::kSculkSensor: sensor_stepped_on(row, at, on); break;
        case gen::block_kind::kSculkShrieker: shrieker_stepped_on(row, at); break;
        case gen::block_kind::kBrittleIce: brittle_ice_stepped_on(row, at, on); break;
        case gen::block_kind::kTurtleEgg:
            if (!carefully) trample_egg(row, at, 100);
            break;
        default:
            if (!carefully) light_redstone_ore(on, at);
    }
}

// What a move said is to be heard (Body::heard), played and taken.
void Game::play_step(u32 row, phys::Body& b) {
    if (UNLIKELY(row < players_.size())) return play_player_step(row, b);
    if (UNLIKELY(b.happened)) tell_move(row, b);  // (Entity.move: it comes down, and is thrown up again, before it steps)
    const u8 heard = b.heard;
    const bool stroke = heard == phys::kHeardSwim;
    b.heard = 0;
    if (UNLIKELY(stroke && ents_.mounted(row))) b.swim_volume = loud_as_steered(row, b.swim_volume, 0.4f);
    const steps::Row& how = steps::kRows[ents_.type[row]];
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    tell_step(row, b, heard, x, y, z);
    if (UNLIKELY(heard == phys::kHeardNothing || !how.heard)) return;  // (a bat's steps are told of, and never heard)
    const entity::Cold* cold = ents_.cold(row);
    // Most steps are out of everybody's hearing and end here: nobody is near its chunk - which despawn_check has asked in
    // this tick already, of a mob that thinks - or it is silent (Entity.playSound: "if (!isSilent())"). How loud it is says
    // whether the list will do: a warden's step, at ten, is heard far beyond it, and asked of everybody. (A block's step is
    // `how.volume` of the block's volume: one at the most in the jar, and with a data pack ten - of which it is a step all the
    // same.) Amethyst counts with nobody there.
    const i32 gallops = !stroke && UNLIKELY(how.how == steps::kHorse) && !(gen::state::kHolds[b.step_on] & gen::state::kLiquid)
                            ? horse_gallops(row)  // (counted whether anybody hears it or not)
                            : 0;
    // SkeletonHorse.getSwimSound, playSwimSound: under water it walks, and is heard to - as loud as that is, whatever its way.
    const bool wades = stroke && UNLIKELY(ents_.type[row] == entity_type::kSkeletonHorse) && b.on_ground;
    const u32 wading = wades ? horse_wades(row) : 0;
    const float loud = wades ? 0.3f : stroke ? std::min(how.swim_most, b.swim_volume * how.swim_scale) : how.volume;
    // (A sound that a data pack has written out may say itself how far it is heard: proto/sounds.hpp.)
    const bool written = UNLIKELY(written_sounds.size() != 0);
    const mobs::SoundSet* const says = how.set && written ? sound_set(row) : nullptr;
    const bool may_be_far = (says && says->step != mobs::kNoSound && sound_reaches_as_it_says(says->step)) ||
                            (written && sound_reaches_as_it_says(world::sounds_of(b.step_on).step));
    const bool unheard = (cold && (cold->bits & entity::cold::kSilent)) ||
                         (loud <= kNearVolume && LIKELY(!may_be_far) && players_near(chunk_of(x), chunk_of(z)).players.empty());
    const u32 id = world::block_of(b.step_on);
    const bool rings = !stroke && base::among(steps::kCrystal, id);
    if (unheard && LIKELY(!rings)) return;
    const auto play = [&](u32 sound, float volume, float pitch) {
        if (!unheard) play_sound_near(sound, sound_source(row), x, y, z, volume, pitch);
    };
    const bool young = cold && is_small(row, *cold);
    if (stroke) {
        // Entity.playSwimSound: "playSound(getSwimSound(), volume, 1.0f + (random.nextFloat() - random.nextFloat()) * 0.4f)"
        play(wading                    ? wading
             : young && how.swim_young ? how.swim_young
                                       : how.swim,
             loud, 1.0f + (random_float() - random_float()) * 0.4f);
        return;
    }
    const world::BlockSounds& block = world::sounds_of(b.step_on);
    switch (how.how) {
        case steps::kCube:  // SulfurCube.playStepSound: "if (!hasBodyItem()) super.playStepSound(pos, blockState)"
            if (!equipment(row, item::equip::kBody).empty()) break;
            [[fallthrough]];
        case steps::kBlock:  // Entity.playStepSound
            play(block.step, block.volume * how.volume, block.pitch);
            break;
        case steps::kSound: {
            u32 sound = how.sound;
            if (const mobs::SoundSet* set = how.set ? sound_set(row) : nullptr) {
                if (UNLIKELY(set->step == mobs::kNoSound)) break;  // "getSoundSet().stepSound().ifPresent(..)"
                sound = set->step;
            } else if ((how.when == steps::kYoung && young) ||
                       (how.when == steps::kOnSand && base::among(steps::kCamelSand, id)) ||
                       (how.when == steps::kInLava && phys::is_in_lava(b))) {
                sound = how.other;
            } else if (UNLIKELY(how.when == steps::kGreen)) {
                sound = steps::kCopperGolem[ents_.shown(row, gen::entity_data::copper_golem::kWeatherState) & 3];
            }
            play(sound, how.volume, 1.0f);
            break;
        }
        case steps::kHorse: {
            // AbstractHorse.playStepSound: nothing on a liquid; what a layer of snow on the block sounds like, not the block.
            if (gen::state::kHolds[b.step_on] & gen::state::kLiquid) break;
            const BlockState above = world_.block(b.step_at[0], b.step_at[1] + 1, b.step_at[2]);
            const bool snowed = world::block_of(above) == world::block_of(static_cast<BlockState>(gen::block::kSnow));
            const BlockState heard_as = snowed ? above : b.step_on;
            const world::BlockSounds& type = world::sounds_of(heard_as);
            if (gallops) {
                // With somebody on it: five steps of its hooves on wood, then every third a gallop (Horse.playGallopSound: and
                // one time in ten its breath), and nothing of the two between.
                if (gallops > 5 && gallops % 3 == 0) {
                    play(gen::sound::kEntityHorseGallop, type.volume * how.volume, type.pitch);
                    if (ents_.type[row] == entity_type::kHorse && random_int(10) == 0)
                        play(young ? gen::sound::kEntityBabyHorseBreathe : gen::sound::kEntityHorseBreathe, type.volume * 0.6f,
                             type.pitch);
                } else if (gallops <= 5) {
                    play(steps::kHorseStepWood, type.volume * how.volume, type.pitch);
                }
                break;
            }
            // "blockSoundSetHolder.isPresent() && blockSoundSetHolder.get().is(BlockSoundSetTags.SOUNDS_WOODEN)"
            const bool wood = gen::tag::has(gen::tag::block_sound_set::kSoundsWooden, world::sound_set_of(heard_as));
            play(wood ? u32{steps::kHorseStepWood} : young ? how.other : how.sound, type.volume * how.volume, type.pitch);
            break;
        }
        default: break;  // kSilent
    }
    if (UNLIKELY(rings)) chime(row, x, y, z, unheard, kNone);
}

// Whether this player is heard once more in this tick - a step, a stroke, a splash -, which is counted. Vanilla has no such
// bound: every packet that takes a step is a sound for everybody near, and a client that has been changed may bring as many
// packets in one loop as its line carries, each properly in a tick of its own (Game::on_move). Eight is over two seconds
// of sprinting - a step every sixth tick -, which an unmodified client brings in one loop only if it, its line or the
// server has stood still for that long. How far it went counts in full: its next step is where it would have been.
bool Game::may_be_heard(u32 pi) {
    static constexpr u8 kInATick = 8;
    Player& p = players_[pi];
    if (UNLIKELY(p.heard == kInATick)) return false;
    ++p.heard;
    return true;
}

// Player.playStepSound, played and taken: from where it was as it took the step (OwnWay::heard_at), which is not where it
// is by now if that was in the middle of a packet, or at the end of a travel that has been undone.
void Game::play_player_step(u32 pi, phys::Body& b) {
    const u8 heard = b.heard;
    b.heard = 0;
    const steps::Row& how = steps::kRows[entity_type::kPlayer];
    const double* const at = players_[pi].own.heard_at;
    const double x = at[0], y = at[1], z = at[2];
    tell_step(pi, b, heard, x, y, z);
    if (UNLIKELY(heard == phys::kHeardNothing)) return;
    // Who walks alone is on the list by itself, and that is all there is to it. (Amethyst counts all the same.)
    const std::span<const u32> near = players_near(chunk_of(x), chunk_of(z)).players;
    // (...unless a data pack has a step of its own that is heard further than the list goes.)
    const bool far = UNLIKELY(written_sounds.size() != 0) && sound_reaches_as_it_says(world::sounds_of(b.step_on).step);
    const bool unheard = !far && (near.empty() || (near.size() == 1 && near[0] == pi));
    const bool rings = heard != phys::kHeardSwim && base::among(steps::kCrystal, world::block_of(b.step_on));
    if (unheard ? LIKELY(!rings) : !may_be_heard(pi)) return;
    const auto play = [&](u32 sound, float volume, float pitch) {
        if (!unheard) play_sound_near(sound, gp::kEntity[entity_type::kPlayer].sound_source, x, y, z, volume, pitch, pi);
    };
    const world::BlockSounds& block = world::sounds_of(b.step_on);
    const auto muffled = [&] { play(block.step, block.volume * 0.05f, block.pitch * 0.8f); };
    if (heard != phys::kHeardStep) {  // Entity.playSwimSound - and of who walks in the water, the block behind it
        play(how.swim, b.swim_volume, 1.0f + (random_float() - random_float()) * 0.4f);
        if (heard == phys::kHeardSwim) return;
        muffled();
    } else {
        // getPrimaryStepSoundBlockPos: what lies on the block is heard in its place, or - a carpet, a layer of snow - with
        // the block under it.
        const BlockState above = world_.block(b.step_at[0], b.step_at[1] + 1, b.step_at[2]);
        const u32 on = world::block_of(above);
        const bool both = base::among(steps::kCombinationStep, on);
        const world::BlockSounds& first = both || base::among(steps::kInsideStep, on) ? world::sounds_of(above) : block;
        play(first.step, first.volume * how.volume, first.pitch);
        if (both) muffled();
    }
    if (UNLIKELY(rings)) chime(pi, x, y, z, unheard, pi);
}

// Entity.shouldPlayAmethystStepSound, playAmethystStepSound: whatever its class plays, or does not, amethyst rings - once
// a second at the most, and the louder the longer it is walked on.
void Game::chime(u32 row, double x, double y, double z, bool unheard, u32 but) {
    Mover& mv = movers_[ents_.slot[row]];
    const i32 now = tick_count(row);
    if (now < mv.chimed + 20) return;
    mv.chime = mv.chime * static_cast<float>(std::pow(0.997, static_cast<double>(now - mv.chimed)));
    mv.chime = std::min(1.0f, mv.chime + 0.07f);
    const float pitch = 0.5f + mv.chime * random_float() * 1.2f;
    if (!unheard)
        play_sound_near(gen::sound::kBlockAmethystBlockChime, sound_source(row), x, y, z, 0.1f + mv.chime * 1.2f, pitch, but);
    mv.chimed = now;
}

// Entity.doWaterSplashEffect, what of it is heard: its bubbles and drops are its clients' own ("addParticle" says nothing on a
// server). A player's is the others' - and a spectator has none (Player.onEnterFluid).
void Game::splash(u32 row, double x, double y, double z, float volume) {
    const bool player = row < players_.size();
    if (player && players_[row].spectator()) return;
    game_event(events::kSplash, x, y, z, row);
    if (player) {
        if (!may_be_heard(row)) return;
    } else if (const entity::Cold* cold = ents_.cold(row); cold && (cold->bits & entity::cold::kSilent)) {
        return;  // Entity.playSound: "if (!isSilent())" - which Player.playSound does not ask
    }
    static constexpr u32 kSplash[] = {gen::sound::kEntityGenericSplash, gen::sound::kEntityHostileSplash,
                                      gen::sound::kEntityAxolotlSplash, gen::sound::kEntityPlayerSplash,
                                      gen::sound::kEntityDolphinSplash};
    static_assert(gp::kSplashGeneric == 0 && gp::kSplashHostile == 1 && gp::kSplashAxolotl == 2 && gp::kSplashPlayer == 3 &&
                  gp::kSplashDolphin == 4);
    const gp::EntityPhysics& how = gp::kEntity[ents_.type[row]];
    // "speed < 0.25f ? getSwimSplashSound() : getSwimHighSpeedSplashSound()" - and only a player has one of its own for the
    // second: what is hostile comes down hard like anything.
    const u32 sound = volume < 0.25f ? kSplash[how.splash]
                      : player       ? gen::sound::kEntityPlayerSplashHighSpeed
                                     : gen::sound::kEntityGenericSplash;
    play_sound(sound, sound_source(row), x, y, z, volume, 1.0f + (random_float() - random_float()) * 0.4f, player ? row : kNone);
}

// Entity.playEntityOnFireExtinguishedSound: its fire went out in a block, or in the rain (Body::extinguished), or - of what lives
// - a fire ended its frost (tick_health). Played and taken - and heard but once in twenty ticks: "if (extinguishSoundCooldown >
// 0) return; extinguishSoundCooldown = 20; if (isSilent()) return", which every base tick takes one of. Whoever burned hears it
// too: it is "level().playSound(null, ...)", and nothing on a client.
void Game::hiss(u32 row, phys::Body& b) {
    constexpr i32 kHissEvery = 20;
    b.extinguished = false;
    if (const u32 slot = ents_.slot[row]; LIKELY(slot < movers_.size())) {
        const i32 now = tick_count(row);
        if (now < movers_[slot].hisses_from) return;
        movers_[slot].hisses_from = java_add(now, kHissEvery);
    }
    if (UNLIKELY(silent(row))) return;
    play_sound(gen::sound::kEntityGenericExtinguishFire, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], 0.7f,
               1.6f + (random_float() - random_float()) * 0.4f);
}

}  // namespace server
