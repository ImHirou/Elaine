// SPDX-License-Identifier: GPL-3.0-or-later
// What data packs say of world generation, in one word. A generated chunk is a function of the seed, its place and that
// (AGENTS.md, rule 12), and it is read once: a world that is started with other packs than it was made with goes on, as in
// vanilla, and where the new chunks lie beside the old ones they may not meet. Vanilla says nothing of it. This server keeps the
// word in world.json, and says so in the log when it is another.
#pragma once

#include <string>
#include <string_view>

#include "server/packs/reading.hpp"

namespace server::packs {

// Of the kinds that a world is made of (Kind::refuses) and that are read here: which entries there are, what the packs' files say
// - their bytes, so one that is written otherwise and says the same is another -, and what is in the tags that those kinds go by.
// `r`: null where no pack is on; `more`: what else goes into it (Once::made_of). "": it is the jar's, all of it.
std::string fingerprint(const Reading* r, std::string_view more);

}  // namespace server::packs
