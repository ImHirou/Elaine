// SPDX-License-Identifier: GPL-3.0-or-later
// The jukebox. Ports of (26.4), each function naming the method it follows:
//   JukeboxBlock (useItemOn, useWithoutItem, setPlacedBy, ownSignal, getAnalogOutputSignal, getStateForPlacement,
//   neighborChanged, updateShape, withUpdatedPlaylistMode, getTicker), JukeboxBlockEntity (setTheItem,
//   notifyItemChangedInJukebox, popOutTheItem, onSongChanged, setRemoved, getComparatorOutput, tickWithRecord, tickWithoutRecord,
//   shouldLoop, isInPlaylistMode, findNextPlaylistPosition, tryToAdvancePlaylist, advancePlaylist, replayCurrentSong),
//   JukeboxSongPlayer (play, stop, tick, setSongWithoutPlaying), JukeboxPlayable (tryInsertIntoJukebox), JukeboxSong (fromStack,
//   hasFinished)
//
// One disc - a stack with jukebox_playable - which a click puts in and a click throws out. A disc that goes in
// plays: every client near is told the song (a level event, which is all the music a server makes), the block
// gives a signal of fifteen every way until the song is over - twenty ticks past its length - and a note rises
// from it once a second. A comparator reads which song the disc is, playing or not.
//
// Under a container (#jukebox_containers: a chest of any kind that is no half of a pair) it plays a list: its block says so
// (`playlist_mode`), an empty one takes the next disc out of the container, and where a song is over the disc goes back to where
// the next one lay, which plays. Which slot it came to last is `playlist_position`; the screen of a chest over a jukebox is one
// of its own that shows it (JukeboxMenu: Menu::jukebox).
//
// The disc is a Chest's one stack (chest_kind): what a hopper puts in and takes out, what is written with the
// chunk. Chest::num has the ticks since the song began [kSongTicks] and the song that plays, + 1 [kSong], the place in the
// playlist [kPlaylist] and whether it has one [kHasPlaylist]; a jukebox ticks with the campfires (Game::tickers_), in the order
// they were made.
#include "item/codec.hpp"
#include "item/food.hpp"
#include "server/game.hpp"
#include "server/items/slots.hpp"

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
bool value_of(BlockState s, u32 stride) { return (s - world::block_info_of(s).first_state) / stride % 2 == 0; }
BlockState with_value(BlockState s, u32 stride, bool on) {
    return value_of(s, stride) == on ? s : static_cast<BlockState>(on ? s - stride : s + stride);
}
bool has_record(BlockState s) { return value_of(s, jukebox::kHasRecordStride); }
constexpr auto kJukebox = static_cast<BlockState>(gen::block::kJukebox);  // (as it is placed: no record in it)

// isMusicDisc: "item.has(DataComponents.JUKEBOX_PLAYABLE)"
bool is_disc(const ItemStack& stack) {
    return !stack.empty() && item::effective(stack, item::component::kJukeboxPlayable).state == item::Patches::State::kSet;
}

}  // namespace

// ---------------------------------------------------------------------------- the playlist

// JukeboxBlockEntity.isInPlaylistMode: what is over it is a container of the tag - of a chest, one that is no half of a pair.
bool Game::jukebox_in_playlist(BlockPos pos) const {
    const BlockState over = state_for_client({pos.x, pos.y + 1, pos.z});
    if (LIKELY(!world::is(over, world::tag::block::kJukeboxContainers))) return false;
    const BlockInfo& info = world::block_info_of(over);
    if (!container_kind(info.kind)) return false;
    // ("ChestBlock.getBlockType(blockAbove) == SINGLE": `type` is single, left, right)
    return info.kind != block_kind::kChest || (over - info.first_state) / gen::props::chest::kTypeStride % 3 == 0;
}

// JukeboxBlock.withUpdatedPlaylistMode
BlockState Game::jukebox_with_mode(BlockState state, BlockPos pos) const {
    return with_value(state, jukebox::kPlaylistModeStride, jukebox_in_playlist(pos));
}

// JukeboxBlockEntity.shouldLoop: a disc is in it, and it plays a list.
bool Game::jukebox_loops(u32 chest) const {
    const Chest& c = chests_[chest];
    return is_disc(c.items[0]) && jukebox_in_playlist({c.x, c.y, c.z});
}

// JukeboxBlockEntity.tryToAdvancePlaylist, findNextPlaylistPosition: the next disc of the container over it, from the slot behind
// the last one on and round again to that. Its disc and that one change places, and that one plays; with no other disc there it
// plays its own once more, where that is wanted (`replay`).
void Game::jukebox_advance(u32 chest, bool replay) {
    Slots::OfBlock above{*this, {chests_[chest].x, chests_[chest].y + 1, chests_[chest].z}};
    // (Where what is in it waits for a map that is still being looked for, so does the list.)
    if (above.look(true) != Slots::OfBlock::kContainer) return;
    Chest& c = chests_[chest];  // (behind that: it may have made a block entity)
    u32 kind = 0, entry = 0;
    const std::span<ItemStack> all = above.stacks(kind, entry);
    const i32 size = static_cast<i32>(all.size());
    const i32 from = std::clamp(c.num[Chest::kHasPlaylist] ? c.num[Chest::kPlaylist] : -1, -1, size);
    i32 next = -1;
    for (i32 offset = 1; offset <= size && next < 0; ++offset)
        if (const i32 slot = (from + offset) % size; is_disc(all[static_cast<usize>(slot)])) next = slot;
    c.num[Chest::kPlaylist] = next, c.num[Chest::kHasPlaylist] = next >= 0;
    if (next < 0) {
        if (replay) jukebox_set_item(chest, c.items[0]);  // replayCurrentSong
        return;
    }
    ItemStack record = all[static_cast<usize>(next)];
    above.set(next, c.items[0]);
    jukebox_set_item(chest, std::move(record));
}

// ---------------------------------------------------------------------------- the song

// JukeboxBlockEntity.onSongChanged: one that plays a list goes on to the next as its song ends; what the signal reaches hears of
// it, and the chunk is to be saved ("setChanged": a comparator looks again).
void Game::jukebox_song_changed(u32 chest) {
    if (chests_[chest].num[Chest::kSong] == 0 && jukebox_loops(chest)) jukebox_advance(chest, true);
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
// 2)", while the block is still the jukebox - and one that plays a list says nothing of the disc it takes), and a disc that has a
// song plays it from its beginning (JukeboxSongPlayer.play); anything else ends what played.
void Game::jukebox_set_item(u32 chest, ItemStack stack) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    c.items[0] = std::move(stack);
    const bool inserted = !c.items[0].empty();
    item::Song song;
    const bool plays = item::song_of(c.items[0], song);
    if (const BlockState state = world_.block(pos.x, pos.y, pos.z); world::block_info_of(state).kind == block_kind::kJukebox) {
        set_block(pos, with_value(state, jukebox::kHasRecordStride, inserted), kUpdateClients);
        if (!inserted || !jukebox_in_playlist(pos))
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
// the middle seven tenths of it, as a block's drop does; under a container, out of the top of that - and the song is over.
void Game::jukebox_pop_out(u32 chest) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    if (c.items[0].empty()) return;
    ItemStack disc = c.items[0].take();
    jukebox_set_item(chest, {});  // removeTheItem: "splitTheItem" -> setTheItem(EMPTY)
    if (UNLIKELY(jukebox_in_playlist(pos))) {
        // "Vec3.atBottomCenterOf(pos).add(0.0, 2.200000047683716, 0.0)"
        spawn_item(std::move(disc), pos.x + 0.5, pos.y + 2.200000047683716, pos.z + 0.5, 10);
    } else {
        // "Vec3.atLowerCornerWithOffset(pos, 0.5, 1.01, 0.5).offsetRandomXZ(random, 0.7F)"
        const double x = (pos.x + 0.5) + static_cast<double>((random_float() - 0.5f) * 0.7f);
        const double z = (pos.z + 0.5) + static_cast<double>((random_float() - 0.5f) * 0.7f);
        spawn_item(std::move(disc), x, pos.y + 1.01, z, 10);  // setDefaultPickUpDelay
    }
    jukebox_song_changed(chest);
}

// The block went, and its block entity with it: preRemoveSideEffects - the disc is thrown out, unless what took
// the block keeps what it held (`spill`) - then setRemoved, which ends the song once more for whoever hears it.
void Game::jukebox_removed(u32 chest, bool spill) {
    if (spill) jukebox_pop_out(chest);
    game_event(events::kJukeboxStopPlay, {chests_[chest].x, chests_[chest].y, chests_[chest].z}, kNone, kJukebox);  // setRemoved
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
    set_block(pos, with_value(world_.block(pos.x, pos.y, pos.z), jukebox::kHasRecordStride, true), kUpdateClients);
}

// JukeboxBlock.getTicker, asked of one that is silent: does it wait for a disc to play?
bool Game::jukebox_waits(const Chest& c) const { return value_of(world_.block(c.x, c.y, c.z), jukebox::kPlaylistModeStride); }

// JukeboxBlockEntity.tickWithRecord, of one whose block says it has a disc: JukeboxSongPlayer.tick - a song that is
// over stops; one that plays shows a note every twentieth tick, of one of four colours ("sendParticles(NOTE, x, y
// + 1.2F, z, 0, color, 0, 0, 1)": a block higher over a container) -, and in the silence a list goes on. tickWithoutRecord, of
// one that has none and plays a list: it looks for the next disc.
void Game::tick_jukebox(u32 chest) {
    Chest& c = chests_[chest];
    const BlockPos pos{c.x, c.y, c.z};
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (UNLIKELY(world::block_info_of(state).kind != block_kind::kJukebox)) return;
    if (!has_record(state)) {
        if (value_of(state, jukebox::kPlaylistModeStride)) jukebox_advance(chest, false);
        return;
    }
    if (c.num[Chest::kSong] == 0) {
        if (jukebox_loops(chest)) jukebox_advance(chest, true);
        return;
    }
    const item::Song song = item::song_by_id(static_cast<u32>(c.num[Chest::kSong] - 1));
    if (song.finished(c.num[Chest::kSongTicks])) return jukebox_stop(chest);
    if (c.num[Chest::kSongTicks] % 20 == 0) {
        game_event(events::kJukeboxPlay, pos, kNone, state);
        const float higher = 1.2f + (jukebox_loops(chest) ? 1.0f : 0.0f);
        const float color = static_cast<float>(random_int(4)) / 24.0f;
        send_particles(gen::particle::kNote, pos.x + 0.5, pos.y + static_cast<double>(higher), pos.z + 0.5, 0,
                       static_cast<double>(color), 0.0, 0.0, 1.0);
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
