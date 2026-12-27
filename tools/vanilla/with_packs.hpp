// SPDX-License-Identifier: GPL-3.0-or-later
// The generator of a world that has data packs, for the programs that the probes ask it with (terrain_dump, feature_dump).
#pragma once

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "base/live.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/once.hpp"
#include "server/packs/reading.hpp"
#include "server/packs/tag_tables.hpp"
#include "server/packs/tags.hpp"
#include "worldgen/biomes.hpp"

// The program's tables with what data packs say of a world, as the server has them from its start on (server/packs/start.cpp:
// read_once), for as long as this runs. `paths`: a folder or a .zip a line, the lowest first. False: one is wrong somewhere,
// which is said.
inline bool with_packs(std::string_view paths) {
    using namespace server::packs;
    static base::LiveRows names;
    static base::LiveTables tables;
    static Once made;
    static std::shared_ptr<const base::LiveRows> of_tags;
    std::vector<Pack> on(1);
    on[0].id = kVanilla, on[0].source = Pack::kBuiltIn;
    while (!paths.empty()) {
        const std::string_view path = paths.substr(0, paths.find('\n'));
        paths.remove_prefix(std::min(path.size() + 1, paths.size()));
        if (path.empty()) continue;
        Pack& p = on.emplace_back();
        p.id = "file/probe" + std::to_string(on.size()), p.path = path, p.archive = path.ends_with(".zip");
    }
    static const Resources files(std::move(on));
    KeptNumbers kept;
    std::string err;
    if (!make_numbers(&files, kept, &takes_entries, names, err)) return std::fprintf(stderr, "%s\n", err.c_str()), false;
    tables.apply(names.patches());
    const Numbers numbers;
    const Compilation lines;
    made.tags = read_tags(&files, numbers, nullptr);
    Problems problems(files);
    read_kinds(Reading{files, numbers, problems, lines, nullptr, made.tags.get()}, made);
    for (const Problems::Wrong& w : problems.all())
        std::fprintf(stderr, "%s %s: %s\n", w.folder.c_str(), w.id.c_str(), w.what.c_str());
    if (!problems.none()) return false;
    tables.apply(made.rows.patches());
    of_tags = tables_of(made.tags.get(), nullptr);
    if (of_tags) tables.apply(of_tags->patches());
    if (!worldgen::biomes_are_whole(err)) return std::fprintf(stderr, "%s\n", err.c_str()), false;
    return true;
}
