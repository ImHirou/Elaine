// SPDX-License-Identifier: GPL-3.0-or-later
// What is held up for as long as the button is down and does nothing else but be seen and heard: a goat's horn, a spyglass.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   InstrumentItem (use, play, getUseDuration), SpyglassItem (use, finishUsingItem, releaseUsing, stopUsing)
//
// That somebody holds one up is told as of whatever is used (Game::start_using: which hand, and what is in it); how it looks -
// the horn at the mouth, the spyglass at the eye - is each client's own.
//
// What is NOT here: the instrument that is written out in a stack in place of its name, which no stack here has
// (item/components.cpp).
#include "item/food.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;

// InstrumentItem.use: of a stack that has an INSTRUMENT, held up for as long as that one sounds, heard by whoever is within
// its range - but for its holder, whose client plays it itself - and not to be used again before it is over. (CONSUME: no arm
// swings. FAIL without one.)
void Game::play_instrument(u32 pi, const ItemStack& in_hand, u32 hand) {
    item::Instrument instrument;
    if (!item::instrument_of(in_hand, instrument)) return;
    const u32 item = in_hand.item();
    // (One that is over at once is held up until it is let go of: "if (--useItemRemaining == 0 ..) completeUsingItem()", which
    // of nought is never.)
    start_using(pi, hand, instrument.ticks > 0 ? instrument.ticks : INT32_MAX);
    // play: "level.playSound(player, player, soundEvent, SoundSource.RECORDS, instrument.range() / 16.0f, 1.0f)"
    entity_sound(ents_.slot[pi], instrument.sound, cb::Sound::kSourceRecords, instrument.range / 16.0f, 1.0f, pi);
    game_event_of(events::kInstrumentPlay, pi);  // "level.gameEvent(INSTRUMENT_PLAY, player.position(), Context.of(player))"
    // "if (durabilityDamage > 0) itemStack.hurtAndBreak(durabilityDamage, player, hand.asEquipmentSlot())" (none of the jar's
    // does)
    if (UNLIKELY(instrument.wear > 0)) hurt_and_break(pi, hand, instrument.wear);
    // ("addCooldown(itemStack, ..)", of what that has left of it: of one that is broken it is air that is not to be used again.)
    const Inventory& inv = players_[pi].menu.inv;
    if (instrument.ticks > 0) add_cooldown(pi, hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand], instrument.ticks);
    award_stat(pi, stat::used(item));
}

// SpyglassItem.use: heard by the others (Player.playSound), and held up for a minute at the most. (CONSUME: no arm swings.)
void Game::raise_spyglass(u32 pi, u32 hand) {
    spyglass_sound(pi, gen::sound::kItemSpyglassUse);
    award_stat(pi, stat::used(gen::item::kSpyglass));
    start_using(pi, hand, kSpyglassTicks);
}

// ...and stopUsing, of one whose button is let go of (releaseUsing), or whose minute is over (finishUsingItem) - not of one
// whose holder takes something else into the hand.
void Game::spyglass_sound(u32 pi, u32 sound) {
    play_sound(sound, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
}

}  // namespace server
