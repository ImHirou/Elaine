// SPDX-License-Identifier: GPL-3.0-or-later
// Who reads what of the packs: each a function in a file of its own beside this one, entered in the row of its kinds
// (server/packs/kinds.cpp). server/packs/reading.hpp says what one is given, docs/conventions/data-packs.md, "A kind of its own",
// how one is written and what holds it to the generated tables.
#pragma once

#include "server/packs/library.hpp"
#include "server/packs/reading.hpp"

namespace server::packs {

// ---- with the start and with every `/reload`: a part of the Library
void read_loot(const Reading& r, Library& out);       // loot.cpp: tables, predicates, item modifiers, numbers, slot sources
void read_recipes(const Reading& r, Library& out);    // recipes.cpp: what is crafted, cooked, cut, forged, brewed
void read_functions(const Reading& r, Library& out);  // functions.cpp: and the tags of them
void read_templates(const Reading& r, Library& out);  // templates.cpp: where each structure template lies

}  // namespace server::packs
