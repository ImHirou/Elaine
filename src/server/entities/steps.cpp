// SPDX-License-Identifier: GPL-3.0-or-later
// What is heard of an entity as it walks and swims, and of its fire as it goes out.
//
// Entity.move ends with applyMovementEmissionAndPlaySound: the way it went is added up, and every so far a step is
// due. That sum, and which block the step is on, is physics' (phys::move, its step_due): it reads what the move has
// read already, and is an addition and a comparison for whatever moves, and nothing for what lies still. Here is the
// rare rest of it - the sound - by the generated row of the type (gen::steps::kRows, tools/mcgen/gen_steps.py):
//   Entity.walkingStepSound, playStepSound and getStepSound of every class that has its own, AbstractHorse's,
//   playAmethystStepSound, waterSwimSound, playSwimSound and getSwimSound
//
// The tick is the entity's, so the sound leaves behind the movement the tracker told of the tick before and ahead of
// what it will tell of this one, as in vanilla (ServerLevel.tick: the chunk source's tick, then the entities').
//
// Left out:
//   * game events: STEP, SWIM and FLAP (no sculk hears here);
//   * whoever rides, which takes no step ("!isPassenger()", asked by Entity.move), and whoever is ridden: a horse's
//     gallop, the rider's part in a stroke (getControllingPassenger);
//   * a player's own steps: its client makes them for itself, and the server owes them to the others: they are the
//     next work on this (docs/conventions/physics.md, "What is heard of it");
//   * the hiss of a freeze that a block ended ("wasFreezing && !isFreezing()"): Body::extinguished is a fire's alone.
#include <algorithm>
#include <cmath>

#include "server/game.hpp"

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

namespace {

template <usize N>
bool one_of(const unsigned short (&ids)[N], u32 id) {
    return std::find(std::begin(ids), std::end(ids), id) != std::end(ids);
}

}  // namespace

// What a move said is to be heard (Body::heard), played and taken.
void Game::play_step(u32 row, phys::Body& b) {
    const bool stroke = b.heard == phys::kHeardSwim;
    b.heard = 0;
    const steps::Row& how = steps::kRows[ents_.type[row]];
    const entity::Cold* cold = ents_.cold(row);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    // Most steps are out of everybody's hearing and end here: nobody is near its chunk - which despawn_check has asked in
    // this tick already, of a mob that thinks - or it is silent (Entity.playSound: "if (!isSilent())"). How loud it is says
    // whether the list will do: a warden's step, at ten, is heard far beyond it, and asked of everybody. (A block's step is
    // `how.volume` of the block's volume, which is one at the most: gen_steps.py looks.) Amethyst counts with nobody there.
    const float loud = stroke ? std::min(how.swim_most, b.swim_volume * how.swim_scale) : how.volume;
    const bool unheard = (cold && (cold->bits & entity::cold::kSilent)) ||
                         (loud <= kNearVolume && players_near(chunk_of(x), chunk_of(z)).players.empty());
    const u32 id = world::block_of(b.step_on);
    const bool rings = !stroke && one_of(steps::kCrystal, id);
    if (unheard && LIKELY(!rings)) return;
    const auto play = [&](u32 sound, float volume, float pitch) {
        if (!unheard) play_sound_near(sound, gp::kEntity[ents_.type[row]].sound_source, x, y, z, volume, pitch);
    };
    const bool young = cold && is_small(row, *cold);
    if (stroke) {
        // Entity.playSwimSound: "playSound(getSwimSound(), volume, 1.0f + (random.nextFloat() - random.nextFloat()) * 0.4f)"
        play(young && how.swim_young ? how.swim_young : how.swim, loud, 1.0f + (random_float() - random_float()) * 0.4f);
        return;
    }
    const world::BlockInfo& block = world::block_info_of(b.step_on);
    switch (how.how) {
        case steps::kBlock:  // Entity.playStepSound
            play(block.step_sound, block.sound_volume * how.volume, block.sound_pitch);
            break;
        case steps::kSound: {
            u32 sound = how.sound;
            if (const mobs::SoundSet* set = how.set ? sound_set(row) : nullptr; set && set->step != mobs::kNoSound)
                sound = set->step;
            else if ((how.when == steps::kYoung && young) || (how.when == steps::kOnSand && one_of(steps::kCamelSand, id)) ||
                     (how.when == steps::kInLava && !b.first_tick && b.lava_height > 0))
                sound = how.other;
            play(sound, how.volume, 1.0f);
            break;
        }
        case steps::kHorse: {
            // AbstractHorse.playStepSound: nothing on a liquid; what a layer of snow on the block sounds like, not the block.
            if (gen::state::kHolds[b.step_on] & gen::state::kLiquid) break;
            const BlockState above = world_.block(b.step_at[0], b.step_at[1] + 1, b.step_at[2]);
            const bool snowed = world::block_of(above) == world::block_of(static_cast<BlockState>(gen::block::kSnow));
            const world::BlockInfo& type = snowed ? world::block_info_of(above) : block;
            const u32 sound = one_of(steps::kHorseWood, type.place_sound) ? steps::kHorseStepWood : young ? how.other : how.sound;
            play(sound, type.sound_volume * how.volume, type.sound_pitch);
            break;
        }
        default: break;  // kSilent
    }
    // Entity.shouldPlayAmethystStepSound, playAmethystStepSound: whatever its class plays, or does not, amethyst rings - once
    // a second at the most, and the louder the longer it is walked on.
    if (LIKELY(!rings)) return;
    Mover& mv = movers_[ents_.slot[row]];
    const i32 now = tick_count(row);
    if (now < mv.chimed + 20) return;
    mv.chime = mv.chime * static_cast<float>(std::pow(0.997, static_cast<double>(now - mv.chimed)));
    mv.chime = std::min(1.0f, mv.chime + 0.07f);
    const float pitch = 0.5f + mv.chime * random_float() * 1.2f;
    play(gen::sound::kBlockAmethystBlockChime, 0.1f + mv.chime * 1.2f, pitch);
    mv.chimed = now;
}

// Entity.playEntityOnFireExtinguishedSound: its fire went out in a block, or in the rain (Body::extinguished) - played and
// taken. It does not ask whether it is silent, and whoever burned hears it too: it is "level().playSound(null, ...)", and
// nothing on a client.
void Game::hiss(u32 row, phys::Body& b) {
    b.extinguished = false;
    play_sound(gen::sound::kEntityGenericExtinguishFire, gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row],
               ents_.z[row], 0.7f, 1.6f + (random_float() - random_float()) * 0.4f);
}

}  // namespace server
