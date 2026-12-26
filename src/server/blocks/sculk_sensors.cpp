// SPDX-License-Identifier: GPL-3.0-or-later
// The sculk sensor and the calibrated one: what is heard near them is a signal.
//
// From the 26.3 jar, each function names the method it follows:
//   SculkSensorBlock (tick, stepOn, onPlace, affectNeighborsAfterRemoval, updateNeighbours, deactivate, activate,
//   tryResonateVibration, getAnalogOutputSignal), CalibratedSculkSensorBlock (getActiveTicks, getStateForPlacement)
//   SculkSensorBlockEntity.VibrationUser and CalibratedSculkSensorBlockEntity.VibrationUser (canReceiveVibration,
//   getBackSignal, onReceiveVibration), VibrationSystem.getRedstoneStrengthForDistance
//
// What it hears comes to it by server/vibrations.cpp. It then is active for thirty ticks - a calibrated one for ten - and gives a
// signal by how near that was, every way and strongly down (a table: gen_game.SIGNALS); a comparator reads what kind of thing it
// was, its frequency. Amethyst beside it rings, which is an event of that same frequency; and that it clicks is one a shrieker
// hears. Behind that it is deaf for ten ticks. A calibrated one hears twice as far, and only the frequency that is the signal at
// its back, if there is one.
//
// What is NOT here: the dust over an active one (animateTick: the client's).
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace sensor = proto::gen::props::sculk_sensor;
namespace calibrated = proto::gen::props::calibrated_sculk_sensor;

namespace {

enum : u32 { kInactive, kActive, kCooldown };  // SculkSensorPhase, by its place in the state
constexpr i32 kCooldownTicks = 10;             // SculkSensorBlock.COOLDOWN_TICKS

// The two are laid out alike, but for `facing` in front of the calibrated one's.
static_assert(sensor::kPowerStride == calibrated::kPowerStride &&
              sensor::kSculk_sensor_phaseStride == calibrated::kSculk_sensor_phaseStride &&
              sensor::kWaterloggedStride == calibrated::kWaterloggedStride);
bool is_calibrated(BlockState s) { return s >= calibrated::kFirst && s < calibrated::kFirst + 4 * calibrated::kFacingStride; }
u32 offset(BlockState s) { return s - (is_calibrated(s) ? calibrated::kFirst : sensor::kFirst); }
u32 phase(BlockState s) { return offset(s) / sensor::kSculk_sensor_phaseStride % 3; }
u32 power(BlockState s) { return offset(s) / sensor::kPowerStride % 16; }
bool wet(BlockState s) { return offset(s) / sensor::kWaterloggedStride % 2 == 0; }
BlockState with(BlockState s, u32 now, u32 strength) {
    return static_cast<BlockState>(
        s + (static_cast<i32>(now) - static_cast<i32>(phase(s))) * static_cast<i32>(sensor::kSculk_sensor_phaseStride) +
        (static_cast<i32>(strength) - static_cast<i32>(power(s))) * static_cast<i32>(sensor::kPowerStride));
}
i32 active_ticks(BlockState s) { return is_calibrated(s) ? 10 : 30; }  // getActiveTicks

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

}  // namespace

bool Game::sensor_ready(BlockState state) { return phase(state) == kInactive; }

// CalibratedSculkSensorBlock.getStateForPlacement: turned the way its placer looks (context.getHorizontalDirection), wet in
// water.
BlockState Game::calibrated_sensor_for_placement(u32 pi, const BlockInfo& block, BlockPos at) const {
    return static_cast<BlockState>(block.first_state +
                                   (horizontal_direction(ents_.yaw[pi]) - world::kNorth) * calibrated::kFacingStride +
                                   (world::holds_water_source(state_for_client(at)) ? 0 : calibrated::kWaterloggedStride));
}

// SculkSensorBlock.onPlace: one that is set with a signal, and no tick to end it, has none ("setBlock(pos, .., 18)").
void Game::sensor_placed(BlockState state, BlockPos pos, BlockState old) {
    if (world::block_of(state) == world::block_of(old)) return;
    if (power(state) > 0 && !has_scheduled_tick(pos, state))
        set_block(pos, with(state, phase(state), 0), kUpdateClients | kUpdateKnownShape);
}

// SculkSensorBlock.updateNeighbours: what is about it, and about the block it stands on.
void Game::sensor_update_neighbours(BlockPos pos, BlockState state) {
    const u32 block = world::block_of(state);
    update_neighbors_at(pos, block);
    update_neighbors_at({pos.x, pos.y - 1, pos.z}, block);
}

// SculkSensorBlock.affectNeighborsAfterRemoval
void Game::sensor_removed(BlockState state, BlockPos pos) {
    if (phase(state) == kActive) sensor_update_neighbours(pos, state);
}

// SculkSensorBlock.tick: what was active is deaf for a while (deactivate), what was deaf hears again.
void Game::tick_sensor(BlockState state, BlockPos pos) {
    if (phase(state) == kActive) {
        set_block(pos, with(state, kCooldown, 0));
        schedule_tick(pos, state, kCooldownTicks);
        sensor_update_neighbours(pos, state);
    } else if (phase(state) == kCooldown) {
        set_block(pos, with(state, kInactive, power(state)));
        if (!wet(state) && ears_may_tell(pos))
            play_sound(gen::sound::kBlockSculkSensorClickingStop, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                       1.0f, random_float() * 0.2f + 0.8f);
    }
}

// SculkSensorBlock.stepOn: what stands on one that is not active is heard by it, though it sneaks - but no warden.
void Game::sensor_stepped_on(u32 row, BlockPos pos, BlockState state) {
    if (phase(state) != kInactive || ents_.type[row] == entity_type::kWarden || !listeners_.any()) return;  // (it is deaf)
    const Ear* ear = ear_at(pos);
    if (!ear) return;
    // "sculkSensor.getVibrationUser().canReceiveVibration(level, pos, GameEvent.STEP, GameEvent.Context.of(onState))"
    if (!sensor_receives(state, pos, events::kStep, pos)) return;
    force_vibration(ear->gadget, events::kStep, row);
}

// VibrationUser.canReceiveVibration: not that the block itself was placed or broken; and it is not active, nor deaf yet
// (canActivate). A calibrated one, before that: what the signal at its back asks for - any, where there is none.
bool Game::sensor_receives(BlockState state, BlockPos pos, u32 event, BlockPos at) const {
    if (phase(state) != kInactive) return false;
    const i32 frequency = events::kRows[event].frequency;
    if (frequency == 0) return false;
    if ((event == events::kBlockDestroy || event == events::kBlockPlace) && at.x == pos.x && at.y == pos.y && at.z == pos.z)
        return false;
    if (UNLIKELY(is_calibrated(state))) {
        // getBackSignal: "level.getSignal(pos.relative(direction), direction)", the way opposite to where it faces
        const u32 back = world::opposite(world::kNorth + offset(state) / calibrated::kFacingStride);
        const i32 asked = get_signal(step(pos, back), back);
        if (asked != 0 && asked != frequency) return false;
    }
    return true;
}

// VibrationUser.onReceiveVibration, and SculkSensorBlock.activate: it is active, with a signal by how near that was.
void Game::sensor_hears(BlockPos pos, const Vibration& heard, float distance) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    Ear* ear = ear_at(pos);
    if (!ear || phase(state) != kInactive) return;
    const i32 frequency = events::kRows[heard.event].frequency;
    ear->number = frequency;
    // getRedstoneStrengthForDistance: "Math.max(1, 15 - Mth.floor(15.0 / (double) listenerRadius * (double) distance))"
    const double scale = 15.0 / static_cast<double>(is_calibrated(state) ? 16 : 8);
    const i32 strength = std::max(1, java_sub(15, floor_int(scale * static_cast<double>(distance))));
    // Who it was: as it was heard, or - out of a tag - who has that uuid now.
    const u32 who = vibration_entity(heard.source);
    const EventSource by = heard.source.entity != 0 ? heard.source : event_source(who);
    set_block(pos, with(state, kActive, static_cast<u32>(strength)));
    schedule_tick(pos, state, active_ticks(state));
    sensor_update_neighbours(pos, state);
    resonate(pos, frequency, who, by);
    post_game_event(events::kSculkSensorTendrilsClicking, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, who, world::Section::kNoState,
                    &by);
    if (!wet(state) && ears_may_tell(pos))
        play_sound(gen::sound::kBlockSculkSensorClicking, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                   random_float() * 0.2f + 0.8f);
}

// SculkSensorBlock.tryResonateVibration: each block of amethyst beside it says the same again, at its own place and by the note
// of that frequency. (Of none - an event that a tag names and no sensor hears - there is nothing to say; vanilla's list has no
// such entry, and its server stops.)
void Game::resonate(BlockPos pos, i32 frequency, u32 who, const EventSource& by) {
    if (frequency < 1 || frequency > 15) return;
    for (u32 dir = 0; dir < 6; ++dir) {
        const BlockPos at = step(pos, dir);
        const BlockState state = world_.block(at.x, at.y, at.z);
        if (LIKELY(!events::in(events::kResonates, world::block_of(state)))) continue;
        post_game_event(events::kResonance[frequency], at.x + 0.5, at.y + 0.5, at.z + 0.5, who, state, &by);
        // NoteBlock.getPitchFromNote: "(float) Math.pow(2.0, (double) (note - 12) / 12.0)"
        const float pitch = static_cast<float>(
            std::pow(2.0, static_cast<double>(static_cast<i32>(events::kResonanceNote[frequency]) - 12) / 12.0));
        if (!ears_may_tell(at)) continue;
        play_sound(gen::sound::kBlockAmethystBlockResonate, cb::Sound::kSourceBlocks, at.x + 0.5, at.y + 0.5, at.z + 0.5, 1.0f,
                   pitch);
    }
}

// SculkSensorBlock.getAnalogOutputSignal: "getPhase(state) == ACTIVE ? sculk.getLastVibrationFrequency() : 0"
i32 Game::sensor_output_signal(BlockState state, BlockPos pos) {
    if (phase(state) != kActive) return 0;
    const Ear* ear = ear_at(pos);
    return ear ? ear->number : 0;
}

}  // namespace server
