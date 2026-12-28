// SPDX-License-Identifier: GPL-3.0-or-later
// Tracker: who has been shown which entity, and the two passes of a tick: who is to see what, and what moved.
// It is the port of vanilla's ChunkMap.TrackedEntity + ServerEntity (26.4), reshaped around two
// facts: every viewer of an entity is sent the SAME bytes, and viewers are few and contiguous.
//
// State
//   seen[player][entity]   one bit per pair, a row of u64 words per player, indexed by DENSE entity
//                          index. "Player p has been sent add_entity for e and no remove since."
//   Sent (per entity)      what viewers were last told: position base, packed rotation, counters -
//                          ServerEntity's fields, 64 bytes.
//
// Each once a tick, as a level's has them: look() behind the packets and the block changes and ahead of the entities' own ticks
// (ServerChunkCache.tick: ChunkMap.tick), tell() behind those and the block entities' (ServerLevel.tick, "entityTracking":
// ChunkMap.sendEntityChanges) - so what an entity did in a tick is told in that tick.
//   look: A. visibility   Only pairs that can have changed are looked at: an entity whose section
//                   changed, a player that sent a movement packet (vanilla re-evaluates on exactly
//                   those two events, ChunkMap.tick / ChunkMap.move), anything new. A player that
//                   moved gets its whole row redone, in two parts:
//                     - against the other players: a SIMD scan over the position columns (players
//                       are the first rows), 64 answers per word, XORed with the row;
//                     - against everything else: the entities it sees are re-tested, and so are
//                       those in the Grid cells its range touches. (One scan over all entities was
//                       the first version: 10 us per player and tick at 20 000 entities.)
//                   Other players only test the entities that moved. Changes append add_entity
//                   bundles / remove_entities to the player's output.
//                   What is made in between - a mob's shot, what a block drops - is shown by show_new(), or as tell() begins:
//                   vanilla shows a new entity where it is added (ChunkMap.addEntity), and it has no tick before the next.
//   tell: B. encode       ServerEntity.sendChanges for every entity, ONCE, into an arena: the packets of
//                   entity e are the bytes [off[e], off[e+1]), in dense order.
//   C. fan out      For each player, each RUN of consecutive set bits [a, b) in its row is one
//                   memcpy of arena[off[a], off[b]) into its output. A player in a crowd sees
//                   everyone, so its row is two runs and its whole update two memcpys.
//
// What reaches the wire is vanilla's, with one deliberate difference: vanilla re-evaluates a pair
// the moment a movement packet is handled, we do it once behind all of a tick's with the positions
// everyone ended up at. A pair that flickered within one tick is not announced twice.
//
// Tick thread only.
#pragma once

#include <array>
#include <vector>

#include <span>

#include "base/buf.hpp"
#include "entity/grid.hpp"
#include "entity/purses.hpp"
#include "entity/store.hpp"
#include "item/stack.hpp"

namespace entity {

// What a player has not been sent yet of the chunks its view holds
// (PlayerChunkSender.pendingChunks): a bit per chunk of the window [x0, x0 + side) x
// [z0, z0 + side), row by row. An entity that stands in such a chunk is not shown to that player
// until the chunk has gone out (ChunkMap.isChunkTracked).
struct PendingChunks {
    const u64* bits = nullptr;
    i32 x0 = 0, z0 = 0;
    u32 side = 0;
    u32 count = 0;  // bits set: 0 for nearly every player nearly always, and then nothing is tested
};

class Tracker {
  public:
    struct Stats {                   // of the last look() and what followed it
        u32 added = 0, removed = 0;  // pairs that started / stopped being visible since look() began
        u32 updated = 0;             // entities that had something to say
        u64 fanout_bytes = 0;        // bytes copied to players in step C
    };

    // `threshold`: the compression threshold all connections use - frames are shared between
    // viewers, so there can only be one. `range_percent`: entity-broadcast-range-percentage.
    Tracker(Store& store, i32 threshold, u32 range_percent = 100);
    ~Tracker();
    Tracker(const Tracker&) = delete;
    Tracker& operator=(const Tracker&) = delete;

    // ---- lifecycle. These wrap Store::create / destroy and keep the tracker's rows in step;
    // `moved` reports the row moves for the caller's own arrays. outs[p] is the output buffer of
    // player row p, for every p < players(), here and below. `seat`: a player's (Store::create).
    u32 spawn(u32 type, bool player, Uuid uuid, double x, double y, double z, float yaw, float pitch, Store::Moves& moved,
              u32 seat = kNone);
    // Tells everyone who sees the entity that it is gone (ChunkMap.removeEntity), then frees it.
    void despawn(u32 ei, base::ByteBuf* const* outs, Store::Moves& moved);
    // A player leaves the level and stays a player (it died: Entity.remove(KILLED), until
    // PlayerList.respawn): who saw it is told it is gone, and it is told the same of all it saw.
    // Its row stays; flag::kGone keeps it out of everybody's sight until it is taken off.
    void vanish(u32 player, base::ByteBuf* const* outs);
    // ChunkMap.addEntity, of a player that comes into a level with its view applied (ServerLevel.addDuringTeleport):
    // "trackedEntity.updatePlayers(level.players())", then every tracked entity's updatePlayer(player) - whoever
    // is to see it is shown it there and then, and it is shown what it is to see, not with the level's next tick.
    // What stands in a chunk that is still to be sent to the one who looks waits for it, as ever - and a chunk that
    // is not loaded yet is not one of those (PlayerChunkSender.isPending): set_pending_chunks and set_cameras are
    // to be as of now.
    void appear(u32 player, base::ByteBuf* const* outs);
    // ChunkMap.addEntity again, of any other: whoever is to see it is shown it as it is made, where here the level's next tick
    // does that. Who gets on it before then is to know what that is: what it is told of it alone - its effects - would be of
    // nobody.
    void show_now(u32 player, u32 e, base::ByteBuf& out);
    // A player's client took an entity away that it sees, and was wrong to: it is shown it anew.
    void show_again(u32 player, u32 e, base::ByteBuf& out);

    // What an entity shows is what it wore as it was last looked at; of one that is new, nothing: show_equipment then finds all
    // of it changed. (Of a player that comes back from death; nobody sees it at that moment.)
    void wears_nothing_yet(u32 e) { drop_equipment(e), owe_no_more(e, ~0u); }
    // An entity that is created moving, right after spawn(): the ServerEntity constructor takes
    // its velocity as the one viewers know - it is in the add_entity they get.
    void created_with_velocity(u32 e) {
        sent_[e].mx = s_.vx[e];
        sent_[e].my = s_.vy[e];
        sent_[e].mz = s_.vz[e];
    }
    // ...and one whose angles were set behind spawn(), before anybody was told of it (Entity.load comes before addEntity).
    void created_turned(u32 e) {
        sent_[e].yaw = proto::pack_degrees(s_.yaw[e]);
        sent_[e].pitch = proto::pack_degrees(s_.pitch[e]);
        sent_[e].head = proto::pack_degrees(s_.head_yaw[e]);
    }
    // ...and one that was set on the ground behind spawn(): "wasOnGround = entity.onGround()" - its first update is no
    // entity_position_sync for that, unless it has left the ground by then.
    void created_on_ground(u32 e) { sent_[e].was = (s_.flags[e] & flag::kOnGround) ? kWasOnGround : 0; }
    // ...or one that was changed after spawn() and before it is looked at, which nobody was shown yet (a spawn egg's tag goes
    // onto the mob the egg has just made): the ServerEntity is made as an entity is added to its level, and takes what it is
    // then - where it stands, how it is turned, how it moves. (Its section is looked at by look(), as of whatever moved.)
    void created_as_it_is(u32 e);

    // The synchronized data of an entity as it is, value by value, and which of them are others by now (a bit each, by accessor):
    // SynchedEntityData.set tells of what is set to something else, and nothing of what is set to what it is. For whoever has
    // set all of it at once - an entity that is loaded over by a tag (Game::DataAccess).
    struct Values {
        std::vector<u8> bytes;
        u32 ends[33] = {};
    };
    void values(u32 e, Values& out);
    u32 changed_since(u32 e, const Values& before);

    // ChunkMap.getPlayerViewDistance: a player is shown nothing further than its view distance.
    void set_view_distance(u32 player, u32 chunks);

    // One entry per player row, read by look() and show_new(); null: every chunk counts as sent.
    void set_pending_chunks(const PendingChunks* per_player) { pending_ = per_player; }

    // ServerPlayer.camera, per player row: the row of the entity it looks through, kNone for its
    // own eyes; null: everybody has their own. Who looks through an entity is told of its
    // attributes what the entity's own client would be - a camera reads the speed and the
    // camera distance of what it is in - where a viewer is told what a client reads of
    // something it merely sees (entity::kShown). And so is who sits on one, whose row stands here
    // then: its client moves that, as fast and as high as that can. `looks`: somebody looks through another - else nobody has to
    // be asked about what carries nobody (watched).
    void set_cameras(const u32* per_player, bool looks) { cameras_ = per_player, looks_ = looks; }
    // One update_attributes about entity `e`, of these attributes (bit = id), into `to`.
    void write_attributes(u32 e, u64 attributes, base::ByteBuf& to);

    void look(base::ByteBuf* const* outs);                             // who sees what, by where everybody is
    void show_new(base::ByteBuf* const* outs);                         // what was made since, to who is to see it
    void tell(base::ByteBuf* const* outs);                             // ...and what has changed about each, to them
    void tick(base::ByteBuf* const* outs) { look(outs), tell(outs); }  // (where nothing happens in between)

    // LivingEntity.detectEquipmentUpdates: `now` is what entity `e` holds and wears, one stack
    // per EquipmentSlot. Whoever sees it is told about the slots that differ from what they were
    // told last (set_equipment; a plain swap of the hands is entity event 55 instead), and
    // whoever comes to see it later is shown all of it with the entity (ServerEntity.sendPairingData).
    // What is heavy of it is owed them (Purses), and told by the end of the tick or a later one.
    void show_equipment(u32 e, const item::ItemStack* now, base::ByteBuf* const* outs);
    // ...and what it holds as the last they were told: a stack per EquipmentSlot, or null for an
    // entity that never showed anything.
    const item::ItemStack* shown_equipment(u32 e) const { return equip_[e] == kNone ? nullptr : equipment_[equip_[e]].slot; }

    // ClientboundSetPassengersPacket of entity `e`, as it is carrying now, into `to`.
    void write_passengers(u32 e, base::ByteBuf& to);
    // Who sits on it, or on who sits on it, is another: how far off it is shown goes by the farthest of them all
    // (ChunkMap.TrackedEntity.getEffectiveRange) - of it, and of what it sits on itself.
    void passengers_changed(u32 e);

    // ServerChunkCache.sendToTrackingPlayers: `framed` packets to everyone who sees entity `e`
    // (not to `e` itself, if it is a player).
    void broadcast(u32 e, std::span<const u8> framed, base::ByteBuf* const* outs);

    // ---- what a player decides the size of - an entity's name, the stack it is, those it holds and wears -, and who pays for
    // the copies its viewers get (entity/purses.hpp; the purses are the game's too: what a block entity shows is paid for out
    // of them). A stack of more than item::kHeavyPatchBytes and a name of more than kHeavyBytes are never told on the spot:
    // the entity is shown, or changes, without them, and they are owed.
    // (Fifty characters, which is what an anvil gives a name, are two hundred bytes at the most.)
    static constexpr u32 kHeavyBytes = 1024;
    Purses& purses() { return purses_; }
    // Whose packet is being handled, as a handle; 0: nobody's. What is made meanwhile is that player's to pay for.
    void set_acting(Handle who) { acting_ = who; }
    // ...and what is changed about an entity that is there: its name.
    void answers_for(u32 e) { by_[e] = acting_; }
    // Whose purse pays for what is done by `by`, while that player is here; and for what happens in a chunk by itself, which has
    // another for what is heavy.
    u32 purse_of(Handle by, i32 cx, i32 cz, bool heavy) const {
        const u32 row = by ? s_.resolve(by) : kNone;
        return row < s_.players() ? s_.slot[row] : purses_.ground(cx, cz, heavy);
    }
    // What is owed of an entity, to as many of those it is owed to as `most` bytes last for (Purses::settle).
    i64 tell_owed(Purses::Debt& d, i64 most, base::ByteBuf* const* outs);

    // Who was shown a frame that holds something since this was cleared last, and which: by their slots (Game::tend_framed).
    std::vector<std::pair<u32, u32>>& frames_shown() { return frames_shown_; }
    // Of the types that ask for it (tell_seen_of): who came to see one of them and who sees one no more, by their slots, in the
    // order it was so since this was cleared last (Game::tell_seen: ServerEntity.addPairing's "entity.startSeenByPlayer(player)",
    // removePairing's "entity.stopSeenByPlayer(player)"). Not told: of a player that leaves the server, and of one of them that
    // is gone, which whoever has it gone knows.
    struct Sighting {
        u32 viewer, slot;
        bool sees;
    };
    std::vector<Sighting>& sightings() { return sightings_; }
    void tell_seen_of(u32 type) { tells_seen_[type] = true; }
    bool sees(u32 player, u32 ei) const { return (row(player)[ei >> 6] >> (ei & 63)) & 1; }
    u32 viewers(u32 ei) const { return sent_[ei].viewers; }
    const Stats& stats() const { return stats_; }

  private:
    // ServerEntity, minus the pointers. Read and written together, one entity at a time: a struct.
    struct Sent {
        double bx, by, bz;    // VecDeltaCodec base: where viewers believe the entity is
        double mx, my, mz;    // lastSentMovement
        u32 tick_count;       // sendChanges calls so far
        u16 teleport_delay;   // updates since the last absolute position
        u16 viewers;          // set bits in this entity's column of `seen`
        i16 since_step;       // SteppedInterpolationTracker.ticksSinceLastStep (living entities)
        u8 yaw, pitch, head;  // lastSentYRot / XRot / YHeadRot, packed degrees
        u8 to_next;           // ticks until the update interval fires; kNever = it never does
        u8 period;            // the update interval
        u8 was;               // kWas*
    };
    static constexpr u8 kNever = 0xFF;
    // Sent::was: wasOnGround; and wasRiding - in one byte, so that who is on its own feet again, which is told where it is in
    // full with its next update, costs everybody else nothing: `was` is not whether it is on the ground.
    static constexpr u8 kWasOnGround = 1, kWasRiding = 2;

    u64* row(u32 player) { return seen_.data() + static_cast<usize>(player) * words_; }
    const u64* row(u32 player) const { return seen_.data() + static_cast<usize>(player) * words_; }

    void reserve(u32 entity_cap, u32 player_cap);
    void apply(const Store::Moves& moved, u32 players_before);
    void full_row(u32 w, base::ByteBuf& out);
    bool in_range(u32 w, u32 e) const {  // ChunkMap.TrackedEntity.updatePlayer's test, for one pair
        const double dx = s_.x[w] - s_.x[e], dz = s_.z[w] - s_.z[e];
        if (dx * dx + dz * dz > std::min(range2_[e], view2_[w])) return false;
        if (UNLIKELY(hiding_) && !shown_to(w, e)) return false;
        return LIKELY(!pending_ || pending_[w].count == 0) || chunk_sent(w, e);
    }
    bool chunk_sent(u32 w, u32 e) const;
    // ServerPlayer.broadcastToPlayer: a spectator is shown to spectators only, and to them nobody
    // who looks through another's eyes. (Entity's own: everything else is shown to anyone.)
    // And who died and is out of the level (kGone) is shown nothing and to nobody.
    bool shown_to(u32 w, u32 e) const {
        if (s_.flags[w] & flag::kGone) return false;
        if (e >= s_.players()) return true;
        if (s_.flags[e] & flag::kGone) return false;
        return !(s_.flags[e] & ((s_.flags[w] & flag::kSpectator) ? flag::kCameraAway : flag::kSpectator));
    }
    bool hiding_ = false;  // some player has kSpectator, kCameraAway or kGone (as of this tick's step A)
    void regrid(u32 e, u64 from_section, u64 to_section);
    void partial_row(u32 w, base::ByteBuf& out);
    void pair(u32 w, u32 e, base::ByteBuf& out);
    void write_bundle(u32 e, u32 owed);
    void unpair(u32 w, u32 e, base::ByteBuf& out);
    void find_hiding();
    void drop_bundles();
    void send_changes(u32 e);
    void fan_out(const u64* bits, u32 n, base::ByteBuf& out);
    u32 non_default(u32 e) const;
    double range2_of(u32 chunks) const;
    static u8* put_hull(u8* p, u32 type, const Hull& h, u32 mask);
    // (`plain`: a stack among it without its components; and the slots of those that are.)
    u8* put_data(u8* p, u32 e, u32 mask, bool plain) const;
    u8* put_shown(u8* p, u32 e, u32 mask) const;
    void write_data(u32 e, u32 mask, base::ByteBuf& to, bool plain = false);
    void sync_attributes(u32 e);
    bool watched(u32 e) const;
    void write_equipment(u32 e, const item::ItemStack* stacks, u32 slots, base::ByteBuf& to, u32 plain = 0);
    void drop_equipment(u32 e);

    Store& s_;
    const PendingChunks* pending_ = nullptr;
    const u32* cameras_ = nullptr;
    bool looks_ = false;
    i32 threshold_;
    u32 range_percent_;

    u32 cap_ = 0;         // entity rows allocated (the store's capacity)
    u32 words_ = 0;       // cap_ / 64: u64 words per row of `seen`
    u32 player_cap_ = 0;  // rows of `seen` allocated
    Sent* sent_ = nullptr;
    double* range2_ = nullptr;  // per entity: (how far it is shown, in blocks)^2; negative = never shown
    u64* section_ = nullptr;    // per entity: the section it was in when visibility was last evaluated
    u32* cell_pos_ = nullptr;   // per entity that is not a player: its position in its Grid cell
    // What viewers were last told an entity holds and wears (LivingEntity.lastEquipmentItems).
    // Few entities have any: one record per entity that ever showed something, found through
    // an index per row.
    struct Equipment {
        item::ItemStack slot[item::equip::kCount];
    };
    // Which of an entity's parts (Purses::kSlots, kName, kStack) have a size, which of them are heavy, and the bytes of those
    // that are not.
    struct Sizes {
        u32 sized = 0, heavy = 0;
        u64 light = 0;
    };
    // What is, or was, owed of an entity: the last debt there was of each part (purses_.find: is it one still?). Few have any.
    struct Owing {
        u32 debt[Purses::kParts];
    };
    Sizes sizes(u32 e, u32 parts) const;
    u32 part_bytes(u32 e, u32 part) const;
    u32 purse_of(u32 e, bool heavy) const;
    u32 parts_changed(u32 e, u32 parts);
    void owe(u32 e, u32 parts, u32 seat);
    void owe_no_more(u32 e, u32 parts);
    void swap_owed_hands(u32 e);
    Purses purses_;
    Handle acting_ = 0;
    Handle* by_ = nullptr;  // per entity that is no player: who made it, or changed last what has a size about it; 0: nobody
    u32* owing_ = nullptr;  // per entity: its record in owings_, kNone = nothing is owed
    std::vector<Owing> owings_;
    std::vector<u32> owings_free_;
    std::vector<u32> looking_;  // scratch: who is owed something, as rows
    u32* equip_ = nullptr;      // per entity: its record in equipment_, kNone = shows nothing
    std::vector<Equipment> equipment_;
    std::vector<u32> equipment_free_;
    Grid grid_;                  // the entities that are not players, by where they are
    std::vector<double> view2_;  // per player: (view distance in blocks)^2
    std::vector<i32> view_;      // per player: view distance in blocks
    std::vector<std::pair<u32, u32>> frames_shown_;
    std::vector<Sighting> sightings_;
    std::vector<Handle> fresh_;  // what was made since look(), and nobody was shown yet
    std::array<bool, proto::gen::entity_type::kCount> tells_seen_{};
    std::vector<u64> seen_;  // [player_cap_][words_]

    std::vector<i32> riders_;  // scratch: the ids of one set_passengers
    base::ByteBuf data_;       // scratch: the entries of one set_entity_data
    base::ByteBuf scratch_;    // scratch: packets on their way to an entity's viewers
    base::ByteBuf arena_;      // step B: this tick's packets, entity after entity
    std::vector<u32> off_;     // entity e's packets are arena_[off_[e], off_[e + 1])
    struct Self {
        u32 entity, off, len;
        bool own;  // in own_, not in arena_: what only the entity's own client - and who looks through it - is told
    };
    std::vector<Self> self_;  // packets that also go to the entity's own client
    base::ByteBuf own_;       // step B: the packets of this tick that no mere viewer gets
    // The pairing bundles encoded this tick, each once: an entity's as it is but for what is heavy of it - and, for those who
    // came when its purse had nothing left, without anything of it that has a size.
    struct Bundle {
        u32 entity;
        Sizes sizes;
        u32 at[2] = {}, len[2] = {};  // in bundles_; 0 long: not needed yet
        u32 paid = 0;                 // how many have been given the first
    };
    base::ByteBuf bundles_;
    std::vector<Bundle> bundled_;
    std::vector<u32> bundle_of_;  // per entity: its place in bundled_ + 1, 0 = it has none this tick
    std::vector<u32> changed_;    // step A: entities to re-evaluate
    std::vector<u64> vis_;        // step A: one freshly computed row
    Stats stats_;
};

}  // namespace entity
