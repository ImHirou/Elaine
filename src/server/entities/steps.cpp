// SPDX-License-Identifier: GPL-3.0-or-later
// What is heard of an entity as it walks and swims.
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
//   * whoever is ridden: a horse's gallop, the rider's part in a stroke (getControllingPassenger);
//   * a player's own steps: its client makes them for itself, and the server owes them to the others
//     (docs/conventions/physics.md, "What is heard of it").
#include <algorithm>
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP
#include PROTO_GEN_STEPS_HPP

namespace server {

using namespace proto;
using world::BlockState;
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
    const u8 heard = b.heard;
    b.heard = 0;
    const steps::Row& how = steps::kRows[ents_.type[row]];
    const entity::Cold* cold = ents_.cold(row);
    const bool young = cold && is_small(row, *cold);
    if (heard == phys::kHeardSwim) {
        // Entity.playSwimSound: "playSound(getSwimSound(), volume, 1.0f + (random.nextFloat() - random.nextFloat()) * 0.4f)"
        const float volume = std::min(how.swim_most, b.swim_volume * how.swim_scale);
        mob_play_sound(row, young && how.swim_young ? how.swim_young : how.swim, volume,
                       1.0f + (random_float() - random_float()) * 0.4f);
        return;
    }
    const world::BlockInfo& block = world::block_info_of(b.step_on);
    const u32 id = world::block_of(b.step_on);
    switch (how.how) {
        case steps::kBlock:  // Entity.playStepSound
            mob_play_sound(row, block.step_sound, block.sound_volume * how.volume, block.sound_pitch);
            break;
        case steps::kSound: {
            u32 sound = how.sound;
            if (const mobs::SoundSet* set = how.set ? sound_set(row) : nullptr; set && set->step != mobs::kNoSound)
                sound = set->step;
            else if ((how.when == steps::kYoung && young) || (how.when == steps::kOnSand && one_of(steps::kCamelSand, id)) ||
                     (how.when == steps::kInLava && !b.first_tick && b.lava_height > 0))
                sound = how.other;
            mob_play_sound(row, sound, how.volume, 1.0f);
            break;
        }
        case steps::kHorse: {
            // AbstractHorse.playStepSound: nothing on a liquid; what a layer of snow on the block sounds like, not the block.
            if (gen::state::kHolds[b.step_on] & gen::state::kLiquid) break;
            const BlockState above = world_.block(b.step_at[0], b.step_at[1] + 1, b.step_at[2]);
            const bool snowed = world::block_of(above) == world::block_of(static_cast<BlockState>(gen::block::kSnow));
            const world::BlockInfo& type = snowed ? world::block_info_of(above) : block;
            const u32 sound = one_of(steps::kHorseWood, type.place_sound) ? steps::kHorseStepWood : young ? how.other : how.sound;
            mob_play_sound(row, sound, type.sound_volume * how.volume, type.sound_pitch);
            break;
        }
        default: break;  // kSilent
    }
    // Entity.shouldPlayAmethystStepSound, playAmethystStepSound: whatever its class plays, or does not, amethyst rings - once
    // a second at the most, and the louder the longer it is walked on.
    if (LIKELY(!one_of(steps::kCrystal, id)) || row < players_.size()) return;
    Mover& mv = movers_[ents_.slot[row]];
    const i32 now = tick_count(row);
    if (now < mv.chimed + 20) return;
    mv.chime = mv.chime * static_cast<float>(std::pow(0.997, static_cast<double>(now - mv.chimed)));
    mv.chime = std::min(1.0f, mv.chime + 0.07f);
    const float pitch = 0.5f + mv.chime * random_float() * 1.2f;
    mob_play_sound(row, gen::sound::kBlockAmethystBlockChime, 0.1f + mv.chime * 1.2f, pitch);
    mv.chimed = now;
}

}  // namespace server
