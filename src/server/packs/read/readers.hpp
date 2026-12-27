// SPDX-License-Identifier: GPL-3.0-or-later
// Who reads what of the packs: each a function in a file of its own beside this one, entered in the row of its kinds
// (server/packs/kinds.cpp). server/packs/reading.hpp says what one is given, docs/conventions/data-packs.md, "A kind of its own",
// how one is written and what holds it to the generated tables.
#pragma once

#include "server/packs/library.hpp"
#include "server/packs/reading.hpp"

namespace server::packs {

struct Once;  // server/packs/once.hpp

// ---- with the start and with every `/reload`: a part of the Library
void read_loot(const Reading& r, Library& out);          // loot.cpp: tables, predicates, item modifiers, numbers, slot sources
void read_advancements(const Reading& r, Library& out);  // advancements.cpp
void read_recipes(const Reading& r, Library& out);       // recipes.cpp: what is crafted, cooked, cut, forged, brewed
void read_functions(const Reading& r, Library& out);     // functions.cpp: and the tags of them
void read_templates(const Reading& r, Library& out);     // templates.cpp: where each structure template lies

// ---- once, before the world is opened: rows of Once, or what it has beside them
void read_tests(const Reading& r, Once& out);   // tests.cpp: test_environment/ and test_instance/, docs/conventions/game-tests.md
void read_trades(const Reading& r, Once& out);  // trades.cpp: villager_trade/ and trade_set/, docs/conventions/trading.md
void read_paintings(const Reading& r, Once& out);     // paintings.cpp: painting_variant/
void read_variants(const Reading& r, Once& out);      // variants.cpp: what an animal is one of, and where it comes: *_variant/
void read_voices(const Reading& r, Once& out);        // voices.cpp: what it sounds like: *_sound_variant/
void read_archetypes(const Reading& r, Once& out);    // archetypes.cpp: sulfur_cube_archetype/
void read_looks(const Reading& r, Once& out);         // looks.cpp: the patterns and materials of trims, of banners, of pots
void read_songs(const Reading& r, Once& out);         // songs.cpp: jukebox_song/
void read_instruments(const Reading& r, Once& out);   // ...and instrument/
void read_chat_types(const Reading& r, Once& out);    // words.cpp: chat_type/
void read_dialogs(const Reading& r, Once& out);       // ...and dialog/
void read_enchantments(const Reading& r, Once& out);  // enchantments.cpp: enchantment/, but for what one does

// ---- ...and what a library has of what was read once, for it goes by the tags
// Library::trades with these tags (null: the jar's), behind `last` (null: there is none before it).
std::shared_ptr<const trades::Stock> trades_with(const proto::Tags* tags, const Library* last);

}  // namespace server::packs
