// SPDX-License-Identifier: GPL-3.0-or-later
// What is held up for as long as the button is down and does nothing else but be seen and heard: a goat's horn.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   InstrumentItem (use, play, getUseDuration)
//
// That somebody holds one up is told as of whatever is used (Game::start_using: which hand, and what is in it); how it looks -
// the horn at the mouth - is each client's own.
//
// What is NOT here: statistics (ITEM_USED); the instrument that is written out in a stack in place of its name, which no stack
// here has (item/components.cpp).
#include "item/food.hpp"
#include "server/game.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;

// InstrumentItem.use: of a stack that has an INSTRUMENT, held up for as long as that one sounds, heard by whoever is within
// its range - but for its holder, whose client plays it itself - and not to be used again before it is over. (CONSUME: no arm
// swings. FAIL without one. No instrument of the jar's wears what it is played on: gen_food.py holds them to that.)
void Game::play_instrument(u32 pi, const ItemStack& held, u32 hand) {
    const item::Instrument* const instrument = item::instrument_of(held);
    if (!instrument) return;
    const u32 item = held.item();
    start_using(pi, hand, instrument->ticks);
    // play: "level.playSound(player, player, soundEvent, SoundSource.RECORDS, instrument.range() / 16.0f, 1.0f)"
    entity_sound(ents_.slot[pi], instrument->sound, cb::Sound::kSourceRecords, instrument->range / 16.0f, 1.0f, pi);
    if (instrument->ticks > 0) add_cooldown(pi, item, instrument->ticks);
}

}  // namespace server
