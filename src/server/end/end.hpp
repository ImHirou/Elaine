// SPDX-License-Identifier: GPL-3.0-or-later
// The end's own: its dragon (server/end/dragon.cpp), the crystals (server/end/crystals.cpp) and the fight that holds them
// together (server/end/fight.cpp: EnderDragonFight). What they ask of each other is declared in Game's block "the end"
// (server/game.hpp), and nothing else of one is another's to read: docs/conventions/end.md.
#pragma once

#include <vector>

#include "base/types.hpp"
#include "proto/wire.hpp"
#include "server/boss_bars.hpp"
#include "worldgen/end_spikes.hpp"

namespace server {

// EnderDragonPhase, by its id - which is what a client is told (EnderDragon.DATA_PHASE) and what a tag says (`DragonPhase`).
namespace dragon_phase {
inline constexpr u8 kHoldingPattern = 0, kStrafePlayer = 1, kLandingApproach = 2, kLanding = 3, kTakeoff = 4, kSittingFlaming = 5,
                    kSittingScanning = 6, kSittingAttacking = 7, kChargingPlayer = 8, kDying = 9, kHovering = 10, kCount = 11;
}  // namespace dragon_phase

// EnderDragon.subEntities, in its order. A client numbers them itself: the part k is the dragon's network id and k + 1
// (EnderDragon.recreateFromPacket), so those eight are nobody else's while there is a dragon.
namespace dragon_part {
inline constexpr u8 kHead = 0, kNeck = 1, kBody = 2, kTail1 = 3, kTail2 = 4, kTail3 = 5, kWing1 = 6, kWing2 = 7, kCount = 8;
}  // namespace dragon_part

// DragonRespawnStage, by its ordinal: how far the calling back of the dragon is.
enum class RespawnStage : u8 {
    kStart,
    kPreparingToSummonPillars,
    kSummoningPillars,
    kSummoningDragon,
    kEnd,
    kNone = 255,  // it is not called back (EnderDragonFight.respawnStage is null)
};

// EnderDragonFight.spawnNewGateway: where the gateway of this number (0 to 19) stands, on a circle about the middle.
proto::BlockPos gateway_place(u32 gateway);

// EnderDragonFight: the end's one fight with its dragon (server/end/fight.cpp, which alone reads and writes it). What of it is
// kept (`dragon_fight.bin`, beside the end's chunks), as vanilla's codec has it...
struct KeptFight {
    bool needs_scan = true;      // needsStateScanning: nothing is known of this end yet - what stands in it is asked
    bool killed = false;         // dragonKilled: there is no dragon, and none is to be made
    bool killed_before = false;  // hasPreviouslyKilledDragon: the egg has been laid
    RespawnStage stage = RespawnStage::kNone;
    i32 respawn_time = 0;
    bool has_dragon = false;  // dragonUUID, and whose
    Uuid dragon{};
    bool has_portal = false;  // exitPortalLocation: the block of the podium's pillar at the height of its rim
    proto::BlockPos portal{};
    std::vector<u8> gateways;    // of the twenty places those that have no gateway yet: the last is the next
    std::vector<Uuid> crystals;  // respawnCrystals: the ones that call it back
};
// dragon_fight.bin (fight.cpp has the layout). read_fight: false of what is no such file - of another version, cut short, or
// with something in it that no fight has; min_y and max_y are the world's.
void write_fight(const KeptFight& f, base::ByteBuf& out);
bool read_fight(std::span<const u8> bytes, i32 min_y, i32 max_y, KeptFight& f);
// How far from the middle of the end the way home can be found to stand, along x or z: a portal's block entity is looked for in
// the chunks within eight (-128 to 143), the pattern begins up to six blocks on from it, and three from there is its pillar.
inline constexpr i32 kPortalReach = 143 + 6 + 3;

// ...and what is not.
struct DragonFight : KeptFight {
    i32 since_seen = 0;       // ticksSinceDragonSeen
    i32 alive_crystals = 0;   // aliveCrystals...
    i32 since_crystals = 0;   // ...and ticksSinceCrystalsScanned
    i32 since_players = 21;   // ticksSinceLastPlayerScan
    BossBar bar;              // dragonEvent
    std::vector<u8> bar_for;  // the custom name of the dragon that the bar's name was made of
    u32 bar_teams = 0;        // ...and the teams there were (Game::teams_seen_): its name is as its team shows it
    worldgen::EndSpike spikes[worldgen::kEndSpikes];
    bool held = false;         // TicketType.DRAGON is there: the arena's chunks stay
    bool arena_ready = false;  // ...and all of them have come (isArenaLoaded)
    bool unsaved = false;
    bool asked = false;      // tryRespawn waits for the chunks it reads: a crystal was put down while they were not there
    bool no_dragon = false;  // the last that was to be made was not (no room for one): tried again a minute on, not every tick
    i32 since_kept = 0;      // ticks since the fight was written as it stands (Game::keep_fight)...
    std::vector<proto::BlockPos> crystals_gone;  // ...and the crystals that were destroyed since
    // Where the fight's dragon is on disk (Game::may_be_written has the rule).
    std::vector<u64> kept_in;  // the chunks (chunk_key) whose bytes have it, as they were last given to the store: one, or two
    u64 kept_at = 0;           // ...and which of them has it as it was last
    std::vector<u64> going;    // the chunks that were given to the store without it, till their file has them so
    bool keep_asked = false;   // it is to be written where it is now...
    bool keep_waited = false;  // ...and a chunk it is no more in cannot be written, or leave, before that
    bool dragon_here = false;  // in this loop: it is in this game, ...
    u64 dragon_in = 0;         // ...and in which chunk
};

}  // namespace server
