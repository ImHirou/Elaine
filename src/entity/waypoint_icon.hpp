// SPDX-License-Identifier: GPL-3.0-or-later
// Waypoint.Icon: what stands for somebody on the locator bars of others - LivingEntity.locatorBarIcon, `locator_bar_icon` in its
// tag -, by entity slot beside the entity table (Store::icons).
//
// Nobody has one until a command or a tag gives it: without, it is as vanilla makes it - the style `minecraft:default`, no colour
// of its own. Written by /waypoint and by what reads a tag alone (Game::Locator: docs/conventions/waypoints.md).
#pragma once

#include <string>
#include <string_view>

#include "base/types.hpp"

namespace entity {

struct WaypointIcon {
    static constexpr std::string_view kDefaultStyle = "minecraft:default";  // WaypointStyleAssets.DEFAULT
    // The most bytes of a style that is kept. (Vanilla has no bound but its packet's, which is 32767 - where it throws, and the
    // connection of whoever was to be told is gone. A style is the name of a file in a resource pack, and it is in every packet
    // about its entity, to everybody: a longer one is none.)
    static constexpr usize kMostStyle = 256;

    std::string style;  // an identifier in full; empty: the default
    bool has_color = false;
    i32 color = 0;  // as it was given: "0xFFRRGGBB" of one that was typed in hex, any int of a tag. Three bytes of it are shown.

    std::string_view shown_style() const { return style.empty() ? kDefaultStyle : std::string_view(style); }
    bool has_data() const { return !style.empty() || has_color; }  // hasData
    void set_style(std::string_view id) { style = id == kDefaultStyle ? std::string_view() : id; }
};

}  // namespace entity
