// SPDX-License-Identifier: GPL-3.0-or-later
// What the packs make of what is read once, ahead of the world (docs/conventions/data-packs.md, "Two moments"): WorldInfo's, for
// as long as the server runs. None of it changes with a `/reload`.
#pragma once

#include <memory>
#include <vector>

#include "base/live.hpp"
#include "base/types.hpp"
#include "proto/static_data.hpp"
#include "proto/tags.hpp"
#include "server/packs/of_the_start.hpp"

namespace server {
struct TestInstance;
struct TrialConfigs;
}  // namespace server

namespace server::packs {

class WrittenSounds;  // server/packs/read/sounds.hpp

struct Once {
    // In the place of the program's own: the registries as they are in this run (proto/registries.hpp), and the rows of whatever
    // a kind that is read once is about - of a registry's entries as many as it has.
    base::LiveRows numbers, rows;
    base::LiveTables tables;  // ...where both have been put there
    // The tests there are, the jar's among them, where a pack touches them (server/tests/registry.hpp has them from then on).
    std::shared_ptr<std::vector<TestInstance>> tests;
    // What no table has a row for (server/packs/of_the_start.hpp has it from then on), and the configs of trial spawners
    // (server/blocks/trial_config.hpp, likewise).
    OfTheStart start;
    std::shared_ptr<const TrialConfigs> trials;
    // The tags as the server started with them (null: the jar's), by which all of this was read, and by which the world is
    // generated for as long as it runs (docs/conventions/data-packs.md, "Tags"): a `/reload` that changes one changes the
    // Library's.
    std::shared_ptr<const proto::Tags> tags;
    // While it is read: the sounds that packs have written out, whichever kind they stand in; then they are rows as all else.
    std::shared_ptr<WrittenSounds> sounds;
    // What a client is told of all that beyond its own copy of the game (server/packs/told.hpp): once, as it is configured.
    proto::ToldEntries told;
    // The world has given numbers to entries that had none (KeptNumbers): its world.json is to say so before a file holds one.
    bool numbered = false;
};

}  // namespace server::packs
