// SPDX-License-Identifier: GPL-3.0-or-later
// /stopwatch: StopwatchCommand (26.3), over the server's one set of them (server/commands/stopwatches.hpp).
#include "server/commands/assorted.hpp"

namespace server {

using cmd::Invocation;
using text::Text;

i32 Game::Assorted::stopwatch(Invocation& in) {
    Stopwatches& all = in.game.shared_.stopwatches();
    const std::string& id = in.value("id")->text;
    const std::string_view what = in.steps[1].name;
    const auto said = [&](std::string_view key) { return Text::translatable(key).arg(Text::literal(id)); };
    const auto none = [&] { return in.fail(Text::translatable("commands.stopwatch.does_not_exist").arg(id)); };
    if (what == "create") {
        if (!all.add(id)) return in.fail(Text::translatable("commands.stopwatch.already_exists").arg(id));
        in.success(said("commands.stopwatch.create.success"));
        return 1;
    }
    if (what == "query") {
        const std::optional<double> elapsed = all.elapsed(id);
        if (!elapsed) return none();
        in.success(said("commands.stopwatch.query").arg(*elapsed));
        return proto::java_int(*elapsed * in.number("scale", 1.0));
    }
    const bool restarts = what == "restart";
    if (!(restarts ? all.restart(id) : all.remove(id))) return none();
    in.success(said(restarts ? "commands.stopwatch.restart.success" : "commands.stopwatch.remove.success"));
    return 1;
}

}  // namespace server
