// SPDX-License-Identifier: GPL-3.0-or-later
// A boss bar: ServerBossEvent - what it shows, and which players of this game are shown it. Whoever has one keeps it (the
// dragon's fight: server/end/fight.cpp) and changes it through Game's bar_* alone (server/boss_bars.cpp), which tell those
// who see it as vanilla's setters do: only what changed, and nobody while it is not visible. What it is made with - its id, its
// name, how it looks - may be written into it before anybody sees it.
#pragma once

#include <vector>

#include "base/types.hpp"
#include "entity/store.hpp"

namespace server {

// BossEvent.BossBarColor and BossBarOverlay, by their ordinals: what the wire has.
namespace bar_color {
inline constexpr u8 kPink = 0, kBlue = 1, kRed = 2, kGreen = 3, kYellow = 4, kPurple = 5, kWhite = 6;
}
namespace bar_overlay {
inline constexpr u8 kProgress = 0, kNotched6 = 1, kNotched10 = 2, kNotched12 = 3, kNotched20 = 4;
}

struct BossBar {
    BossBar() = default;
    // Whoever is shown one is taken off it when it goes (Game::shown_bars_, which has the bar's address): one that anybody
    // sees stays where it is, and is told to go (bar_remove_all) before it does.
    BossBar(const BossBar&) = delete;
    BossBar& operator=(const BossBar&) = delete;

    Uuid id{};
    std::vector<u8> name;  // a text component as a tag (type, payload), as a name is held (entity::Cold::name)
    float progress = 1.0f;
    u8 color = bar_color::kPink, overlay = bar_overlay::kProgress;
    bool darkens_screen = false, plays_music = false, makes_fog = false;
    bool visible = true;
    // It is the server's, not a dimension's (`/bossbar`: server/commands/bossbar.cpp): who goes to another dimension goes on
    // seeing it. Any other is a thing of its dimension, and who leaves that is taken off it before it goes.
    bool everywhere = false;
    std::vector<entity::Handle> players;  // whom it is shown to, in no order: of one that is gone from this game nothing is left
};

// A bar as somebody's client has it: what goes along with a player from one dimension to another (Traveller::bars).
struct BarSeen {
    Uuid id{};
    std::vector<u8> name;
    float progress = 0.0f;
    u8 color = 0, overlay = 0, properties = 0;
};

}  // namespace server
