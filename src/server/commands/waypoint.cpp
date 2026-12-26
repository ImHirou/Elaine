// SPDX-License-Identifier: GPL-3.0-or-later
// /waypoint: WaypointCommand (26.3), a method of its for each. (WaypointArgument, HexColorArgument: server/commands/command.cpp.)
//
// One thing is not vanilla's: there "source.getLevel().getWaypointManager()" is the dimension the line was typed in, whoever it
// is about. Of somebody who is in another one the icon is changed, and everybody in the first is then shown somebody who is not
// there, from there on; those who are where that one is see nothing of it. Here it is the dimension that one is in.
#include <cstdio>

#include "server/commands/command.hpp"
#include "server/locator.hpp"
#include "server/records/scores.hpp"
#include "text/text.hpp"

namespace server {

using cmd::Invocation;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

}  // namespace

// "waypoints.stream().map(...)": the order of a hash set of entities, by numbers that are another server's; here that in which
// they have their columns, which is the one they came in but for whose was given back.
i32 Game::Locator::list(Invocation& in) {
    Game& g = in.game;
    const Waypoints& w = g.waypoints_;
    const std::string dimension(g.dim_.name);
    if (w.count() == 0) {
        in.success(tr("commands.waypoint.list.empty").arg(dimension), false);
        return 0;
    }
    std::vector<Text> names;
    w.each([&](u32 s) {
        const u32 row = g.ents_.resolve(w.whose(s));
        if (row == kNone) return;
        // "livingEntity.getFeedbackDisplayName().copy().withStyle(s -> s.withClickEvent(...).withHoverEvent(...).withColor(
        // transmitter.waypointIcon().color.orElse(-1)))": its own colour, and not its team's.
        const entity::WaypointIcon* const icon = g.ents_.icons.find(g.ents_.slot[row]);
        const std::string at = std::to_string(proto::floor_int(g.ents_.x[row])) + " " +
                               std::to_string(proto::floor_int(g.ents_.y[row])) + " " +
                               std::to_string(proto::floor_int(g.ents_.z[row]));
        names.push_back(Scores::holder(g, row)
                            .shown.suggest_command("/execute in " + dimension + " run tp @s " + at)
                            .hover_text(tr("chat.coordinates.tooltip"))
                            .rgb(icon && icon->has_color ? static_cast<u32>(icon->color) : ~0u));
    });
    const i32 count = static_cast<i32>(w.count());
    // ComponentUtils.formatList: the one, or all of them with grey commas between.
    Text all;
    if (names.size() == 1) {
        all = std::move(names[0]);
    } else {
        for (usize i = 0; i < names.size(); ++i) {
            if (i) all.append(Text::literal(", ").color(Color::kGray));
            all.append(std::move(names[i]));
        }
    }
    in.success(tr("commands.waypoint.list.success").arg(count).arg(dimension).arg(std::move(all)), false);
    return count;
}

// mutateIcon: "untrackWaypoint(waypoint); iconConsumer.accept(waypoint.waypointIcon()); trackWaypoint(waypoint)" - so whoever is
// named is one of those `list` tells of from then on, whatever its range. (Every one of them returns 0, and has not failed.)
i32 Game::Locator::modify(Invocation& in, u32 slot) {
    Game& g = in.game;
    const u32 row = g.ents_.by_slot(slot);
    if (row == kNone || !g.living(row)) return in.fail(tr("argument.waypoint.invalid"));  // "instanceof WaypointTransmitter"
    entity::WaypointIcon icon;
    if (const entity::WaypointIcon* const has = g.ents_.icons.find(slot)) icon = *has;
    Text said;
    if (in.has("style")) {
        const cmd::Value* const style = in.value("style");
        const std::string_view name = style ? std::string_view(style->text) : entity::WaypointIcon::kDefaultStyle;
        if (name.size() > entity::WaypointIcon::kMostStyle)
            return in.fail(Text::literal("The name of a style that long is not supported by this server"));
        icon.set_style(name);
        said = tr("commands.waypoint.modify.style");
    } else if (const cmd::Value* const color = in.value("color")) {
        icon.has_color = true;
        said = tr("commands.waypoint.modify.color");
        if (color->type == cmd::Type::kTeamColor) {
            const Color named = static_cast<Color>(color->integer);
            icon.color = static_cast<i32>(text::rgb_of(named));
            said.arg(Text::literal(color->text).color(named));
        } else {
            // "HexFormat.of().withUpperCase().toHexDigits(ARGB.color(0, color), 6)"
            icon.color = color->integer;
            char digits[8];
            std::snprintf(digits, sizeof digits, "%06X", static_cast<unsigned>(icon.color) & 0xFFFFFFu);
            said.arg(Text::literal(digits).rgb(static_cast<u32>(icon.color)));
        }
    } else {
        icon.has_color = false, icon.color = 0;
        said = tr("commands.waypoint.modify.color.reset");
    }
    untrack(g, slot);
    take_icon(g, row, icon);
    // (Who is out of the level, dead or on its way to another, is on nobody's bar until it is in one again.)
    if (row >= g.players_.size() || !(g.ents_.flags[row] & entity::flag::kGone)) track(g, row);
    in.success(said, false);
    return 0;
}

}  // namespace server
