// SPDX-License-Identifier: GPL-3.0-or-later
// What features ask of the readers of structures (feature_rows.hpp): a template by its name, a list of processors.
#include "server/packs/read/feature_rows.hpp"
#include "worldgen/template.hpp"

namespace server::packs {

// (A pack's own are not read yet: one that a feature names keeps the server from starting, and is named.)
u32 template_row(const Reading& r, Once&, Record& in, const std::string& id) {
    const usize colon = id.find(':');
    const auto stack = r.files.stack(std::string_view(id).substr(0, colon), "structure/" + id.substr(colon + 1) + ".nbt");
    const u32 row = worldgen::find_template(id);
    if (row != ~0u && (stack.empty() || r.files.own(stack.back()))) return row;
    in.no("This server does not read the template " + id + " yet");
    return 0;
}

ft::ProcessorList processors_of(const Reading& r, Once& out, Record& in, std::string_view key) {
    WorldRows& rows = world_rows_of(r, out);
    const std::string before = std::exchange(rows.lacks, {});
    const ft::ProcessorList its = rows.processors(in, key);
    if (const std::string lacks = std::exchange(rows.lacks, before); in.good() && !lacks.empty())
        in.no("This server does not read " + lacks + " yet (" + std::string(key) + ")");
    return its;
}

}  // namespace server::packs
