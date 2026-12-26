// SPDX-License-Identifier: GPL-3.0-or-later
// `/execute` (ExecuteCommand): what each of its stages makes of who runs a line (server/commands/run.hpp).
#include "server/commands/run.hpp"

#include <utility>

#include "server/dimensions.hpp"

namespace server {

using text::Text;

bool Game::Run::modify(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who, const Runner&, bool forked, usize) {
    const KeptLine::Part& part = line->parts[stage];
    // DimensionArgument.getDimension: "Unknown dimension '%s'", when the line runs.
    const std::string& name = part.v[0]->text;
    const u32 to = g.there_.named(name);
    if (to == kDimensionCount) {
        if (forked) return who.clear(), true;
        wrong(who[0].source, Text::translatable("argument.dimension.invalid").arg(name), forked);
        return false;
    }
    for (Runner& r : who) {
        // CommandSourceStack.withLevel: the same level is no change; another moves where "~" is by what a
        // block of the one is across in the other (DimensionType.getTeleportationScale), and not its height.
        cmd::Source& s = r.source;
        if (to == s.dimension) continue;
        const double scale = type_of(kDimensions[s.dimension]).coordinate_scale / type_of(kDimensions[to]).coordinate_scale;
        s.x *= scale;
        s.z *= scale;
        s.dimension = static_cast<u8>(to);
    }
    return true;
}

bool Game::Run::functions(const KeptLines::Line&, u32, const cmd::Source&, bool) { return false; }
KeptLines::Body Game::Run::function(u32, const cmd::Source&, bool) { return {}; }

}  // namespace server
