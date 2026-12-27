// SPDX-License-Identifier: GPL-3.0-or-later
// What a wolf is one of: `wolf_variant/*.json` (WolfVariant.DIRECT_CODEC). To the server a wolf's is a number: what it looks like
// is the client's, and which of them comes where is asked of `spawn_conditions`.
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

namespace {

// SpawnPrioritySelectors.CODEC: of each when it holds - always, where that is not said - and how much it counts. (They are held
// to be what they are to be. Nobody asks them yet: a wolf that comes by itself is one of the jar's.)
void spawn_conditions(Record& of) {
    of.each("spawn_conditions", [](Record& selector) {
        selector.whole("priority");
        selector.within_if_there("condition", [](Record& when) {  // SpawnCondition.CODEC
            const std::string type = when.id("type");
            if (type == "minecraft:biome")
                when.entries("biomes", "worldgen/biome");
            else if (type == "minecraft:structure")
                when.entries("structures", "worldgen/structure");
            else if (type == "minecraft:moon_brightness")
                when.range("range");
            else if (when.good())
                when.no("Unknown registry key in minecraft:spawn_condition_type: " + type);
        });
    });
}

}  // namespace

void read_wolves(const Reading& r, Once&) {
    r.each("wolf_variant", [&](const Element& e, std::string& why) {
        Record wolf(r, e, why);
        for (const std::string_view age : {"assets", "baby_assets"})
            wolf.within(age, [](Record& its) { its.id("wild"), its.id("tame"), its.id("angry"); });
        spawn_conditions(wolf);
        return wolf.good();
    });
}

}  // namespace server::packs
