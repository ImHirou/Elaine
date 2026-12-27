// SPDX-License-Identifier: GPL-3.0-or-later
// What data packs say of world generation, in one word. A generated chunk is a function of the seed, its place and that
// (AGENTS.md, rule 12), and it is read once: a world that is started with other packs than it was made with goes on, as in
// vanilla, and where the new chunks lie beside the old ones they may not meet. Vanilla says nothing of it. This server keeps the
// word in world.json, and says so in the log when it is another.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "server/packs/reading.hpp"

namespace server::packs {

// Of the kinds that a world is made of (Kind::refuses) and that are read here: which entries there are, and what the packs' files
// say - their bytes, so one that is written otherwise and says the same is another. And of the tags that vanilla's generation
// goes by, those that hold something else than the jar's: what its files name, and what its code asks (tags_of_generation). "":
// it is the jar's, all of it. (A tag that a block asks as it is put somewhere - may this flower stand here - is not in it.)
// `r`: null where no pack is on; `more`: what else goes into it (Once::made_of).
std::string fingerprint(const Reading* r, std::string_view more);

// A registry and a tag of it, in full.
std::span<const std::pair<std::string_view, std::string_view>> tags_of_generation();

}  // namespace server::packs
