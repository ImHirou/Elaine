// SPDX-License-Identifier: GPL-3.0-or-later
// The jukebox. Ports of (26.3), each function naming the method it follows:
//   JukeboxBlock (useItemOn, useWithoutItem, setPlacedBy, ownSignal, getAnalogOutputSignal),
//   JukeboxBlockEntity (setTheItem, notifyItemChangedInJukebox, popOutTheItem, onSongChanged, setRemoved,
//   getComparatorOutput, tick), JukeboxSongPlayer (play, stop, tick, setSongWithoutPlaying),
//   JukeboxPlayable (tryInsertIntoJukebox), JukeboxSong (fromStack, hasFinished)
//
// One disc - a stack with jukebox_playable - which a click puts in and a click throws out. A disc that goes in
// plays: every client near is told the song (a level event, which is all the music a server makes), the block
// gives a signal of fifteen every way until the song is over - twenty ticks past its length - and a note rises
// from it once a second. A comparator reads which song the disc is, playing or not.
//
// The disc is a Chest's one stack (chest_kind): what a hopper puts in and takes out, what is written with the
// chunk. Chest::num has the ticks since the song began [kSongTicks] and the song that plays, + 1 [kSong]; a
// jukebox ticks with the campfires (Game::tickers_), in the order they were made.
#include "item/food.hpp"
#include "server/game.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace jukebox = proto::gen::props::jukebox;

namespace {

constexpr u32 kEventPlay = 1010;  // LevelEvent.SOUND_PLAY_JUKEBOX_SONG: `data` is the song's id in its registry
constexpr u32 kEventStop = 1011;  // LevelEvent.SOUND_STOP_JUKEBOX_SONG

// JukeboxBlock's has_record and playlist_mode: each true, false.
u32 value_of(BlockState s, u32 stride) { return (s - world::block_info_of(s).first_state) / stride % 2; }
bool has_record(BlockState s) { return value_of(s, jukebox::kHasRecordStride) == 0; }
BlockState with_record(BlockState s, bool has) {
    return static_cast<BlockState>(s + ((has ? 0 : 1) - static_cast<i32>(value_of(s, jukebox::kHasRecordStride))) *
                                           static_cast<i32>(jukebox::kHasRecordStride));
}
constexpr auto kJukebox = static_cast<BlockState>(gen::block::kJukebox);  // (as it is placed: no record in it)

}  // namespace

// JukeboxBlockEntity.onSongChanged: what the signal reaches hears of it, and the chunk is to be saved
// ("setChanged": a comparator looks again).
void Game::jukebox_song_changed(u32 chest) {
    const BlockPos pos{chests_[chest].x, chests_[chest].y, chests_[chest].z};
    update_neighbors_at(pos, world::block_of(kJukebox));
    world_.mark_dirty(pos.x, pos.z);
    if (world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind == block_kind::kJukebox) container_changed(pos);
}

// JukeboxSongPlayer.stop: of one that plays - the song ends for every client near, and the signal with it.
void Game::jukebox_stop(u32 chest) {
    Chest& c = chests_[chest];
    if (c.num[Chest::kSong] == 0) return;
    c.num[Chest::kSong] = 0;
    c.num[Chest::kSongTicks] = 0;
    game_event(events::kJukeboxStopPlay, {c.x, c.y, c.z}, kNone, world_.block(c.x, c.y, c.z));
    level_event(kEventStop, {c.x, c.y, c.z}, 0);
    jukebox_song_changed(chest);
}

// JukeboxBlockEntity.setTheItem: the block says whether a disc is in it (notifyItemChangedInJukebox: "setBlock(...,
// 2)", while the block is still the jukebox), and a disc that has a song plays it from its beginning
// (JukeboxSongPlayer.play); anything else ends what played.
void Game::jukebox_set_item(u32 chest, ItemStack stack) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    c.items[0] = std::move(stack);
    const bool inserted = !c.items[0].empty();
    item::Song song;
    const bool plays = item::song_of(c.items[0], song);
    if (const BlockState state = world_.block(pos.x, pos.y, pos.z); world::block_info_of(state).kind == block_kind::kJukebox) {
        set_block(pos, with_record(state, inserted), kUpdateClients);
        game_event(events::kBlockChange, pos, kNone, world_.block(pos.x, pos.y, pos.z));
    }
    if (inserted && plays) {
        c.num[Chest::kSong] = static_cast<i32>(song.id + 1);
        c.num[Chest::kSongTicks] = 0;
        level_event(kEventPlay, pos, static_cast<i32>(song.id));
        jukebox_song_changed(chest);
    } else {
        jukebox_stop(chest);
    }
}

// JukeboxBlockEntity.popOutTheItem: the disc flies out over the box - from a little above its top, somewhere in
// the middle seven tenths of it, as a block's drop does - and the song is over.
void Game::jukebox_pop_out(u32 chest) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    if (c.items[0].empty()) return;
    ItemStack disc = c.items[0].take();
    jukebox_set_item(chest, {});  // removeTheItem: "splitTheItem" -> setTheItem(EMPTY)
    // "Vec3.atLowerCornerWithOffset(pos, 0.5, 1.01, 0.5).offsetRandomXZ(random, 0.7F)"
    const double x = (pos.x + 0.5) + static_cast<double>((random_float() - 0.5f) * 0.7f);
    const double z = (pos.z + 0.5) + static_cast<double>((random_float() - 0.5f) * 0.7f);
    spawn_item(std::move(disc), x, pos.y + 1.01, z, 10);  // setDefaultPickUpDelay
    jukebox_song_changed(chest);
}

// The block went, and its block entity with it: preRemoveSideEffects - the disc is thrown out, unless what took
// the block keeps what it held (`spill`) - then setRemoved, which ends the song once more for whoever hears it.
void Game::jukebox_removed(u32 chest, bool spill) {
    if (spill) jukebox_pop_out(chest);
    game_event(events::kJukeboxStopPlay, {chests_[chest].x, chests_[chest].y, chests_[chest].z}, kNone,
               with_record(kJukebox, true));  // setRemoved
    level_event(kEventStop, {chests_[chest].x, chests_[chest].y, chests_[chest].z}, 0);
}

// JukeboxBlockEntity.loadAdditional: "ticks_since_song_started", of a tag that has it - the song of the disc goes on
// from there, heard by nobody anew (setSongWithoutPlaying: unless it would be over by then).
void Game::jukebox_resume(u32 chest, i64 ticks) {
    Chest& c = chests_[chest];
    item::Song song;
    if (!item::song_of(c.items[0], song) || song.finished(ticks)) return;
    c.num[Chest::kSong] = static_cast<i32>(song.id + 1);
    c.num[Chest::kSongTicks] = static_cast<i32>(std::clamp<i64>(ticks, INT32_MIN, INT32_MAX));
}

// JukeboxBlock.setPlacedBy: a jukebox whose item carried a disc (BLOCK_ENTITY_DATA with a RecordItem, which is
// in the block entity by now) says so - "setBlock(pos, state.setValue(HAS_RECORD, true), 2)".
void Game::jukebox_placed(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || chests_[ref->data].items[0].empty()) return;
    set_block(pos, with_record(world_.block(pos.x, pos.y, pos.z), true), kUpdateClients);
}

// JukeboxSongPlayer.tick (JukeboxBlock.getTicker: of a jukebox whose state says it has a disc): a song that is
// over stops; one that plays shows a note every twentieth tick - of one of four colours, "sendParticles(NOTE, x, y
// + 1.2F, z, 0, color, 0, 0, 1)".
void Game::tick_jukebox(u32 chest) {
    Chest& c = chests_[chest];
    if (LIKELY(c.num[Chest::kSong] == 0)) return;
    const BlockPos pos{c.x, c.y, c.z};
    if (!has_record(world_.block(pos.x, pos.y, pos.z))) return;
    const item::Song song = item::song_by_id(static_cast<u32>(c.num[Chest::kSong] - 1));
    if (song.finished(c.num[Chest::kSongTicks])) return jukebox_stop(chest);
    if (c.num[Chest::kSongTicks] % 20 == 0) {
        game_event(events::kJukeboxPlay, pos, kNone, world_.block(pos.x, pos.y, pos.z));
        const float color = static_cast<float>(random_int(4)) / 24.0f;
        send_particles(gen::particle::kNote, pos.x + 0.5, pos.y + 1.2000000476837158, pos.z + 0.5, 0, static_cast<double>(color),
                       0.0, 0.0, 1.0);
    }
    ++c.num[Chest::kSongTicks];
}

// JukeboxBlock.ownSignal: "jukebox.getSongPlayer().isPlaying()".
bool Game::jukebox_plays(BlockPos pos) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    return ref && !(ref->data & kOpaqueBlockEntity) && chests_[ref->data].num[Chest::kSong] != 0;
}

// JukeboxBlockEntity.getComparatorOutput: the song of its disc's - one that is over too.
u32 Game::jukebox_output_signal(BlockPos pos) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    item::Song song;
    return ref && !(ref->data & kOpaqueBlockEntity) && item::song_of(chests_[ref->data].items[0], song) ? song.comparator : 0;
}

// JukeboxBlock.useItemOn: into one that is empty, a disc from either hand (JukeboxPlayable.tryInsertIntoJukebox).
// Whatever else - TRY_WITH_EMPTY_HAND - is useWithoutItem, the main hand's: the disc is thrown out.
Game::Used Game::use_jukebox(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    item::Song song;
    if (!has_record(state) && item::song_of(held, song)) {
        if (!ref || (ref->data & kOpaqueBlockEntity)) return of_item(Used::kSuccess);
        ItemStack inserted = held.with_count(1);  // "toInsert.consumeAndReturn(1, player)"
        consume(pi, hand);
        jukebox_set_item(ref->data, std::move(inserted));
        game_event(events::kBlockChange, pos, pi, state);
        award_stat(pi, stat::gen::kPlayRecord);
        return of_item(Used::kSuccess);
    }
    if (hand != cb::SwingAnimation::kMainHand || !has_record(state) || !ref || (ref->data & kOpaqueBlockEntity))
        return Used::kPass;
    jukebox_pop_out(ref->data);
    return Used::kSuccess;
}

}  // namespace server
