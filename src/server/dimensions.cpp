// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/dimensions.hpp"

#include <algorithm>
#include <cstring>
#include <utility>

#include "base/live.hpp"
#include "proto/identifier.hpp"

namespace server {

LIVE_TABLE constinit base::Rows<DimensionRow> kDimensions{kOwnDimensions};
LIVE_TABLE constinit u32 dimensions_there = static_cast<u32>(std::size(kOwnDimensions));

u32 dimension_named(std::string_view name) {
    const auto at = std::ranges::find(kDimensions, name, &DimensionRow::name);
    return at != kDimensions.end() ? static_cast<u32>(at - kDimensions.begin()) : kNoDimension;
}

u32 dimension_from_file(u32 number) {
    if (LIKELY(number < kDimensions.size()) && LIKELY(kDimensions[number].in_file == number)) return number;
    const auto at = std::ranges::find(kDimensions, number, &DimensionRow::in_file);
    return at != kDimensions.end() ? static_cast<u32>(at - kDimensions.begin()) : kNoDimension;
}

bool of_the_dimensions(const void* at) { return at == &kDimensions || at == &dimensions_there; }

namespace {

// The folder a dimension is kept in: x/a/b of x:a/b, as vanilla's is ("root.resolve(namespace, path)", which may not lead out of
// the root). It lies in that of x:a where there is one, beside its regions and whatever else a game keeps there. Every file there
// has a dot in its name, and none ends with a `~`: a part with a dot in it has one behind it, and so no dimension is in the way
// of another's files, whatever it is called. "": what is no name or leads elsewhere, or is longer than a system has folders for.
std::string folder_of(std::string_view name) {
    constexpr usize kMostOfAPart = 200, kMostOfAll = 1000;
    proto::Identifier id;
    if (name.size() > kMostOfAll || !proto::parse_identifier(name, id)) return {};
    const auto leads_elsewhere = [](std::string_view part) {
        return part.empty() || part == "." || part == ".." || part.size() > kMostOfAPart;
    };
    std::string folder;
    const auto put = [&](std::string_view part) {
        if (!folder.empty()) folder += '/';
        folder += part;
        if (part.find('.') != part.npos) folder += '~';
    };
    if (leads_elsewhere(id.ns)) return {};
    put(id.ns);
    for (std::string_view left = id.path;;) {
        const usize slash = left.find('/');
        const std::string_view part = left.substr(0, slash);
        if (leads_elsewhere(part)) return {};
        put(part);
        if (slash == std::string_view::npos) return folder;
        left.remove_prefix(slash + 1);
    }
}

// What its thread is called: fifteen letters are all the system keeps. Of two that begin alike each has its number.
std::string thread_of(std::string_view path, u32 number, std::span<const std::string> taken) {
    constexpr usize kMost = 15;
    std::string whole = "tick-" + std::string(path.substr(path.find('/') + 1));
    if (whole.size() <= kMost && std::ranges::find(taken, whole) == taken.end()) return whole;
    const std::string end = "~" + std::to_string(number);
    return whole.substr(0, kMost - end.size()) + end;
}

}  // namespace

bool lay_dimensions(std::vector<DimensionRow> rows, std::span<const std::string> kept, base::LiveRows& out, std::string& err) {
    constexpr u32 kOwn = static_cast<u32>(std::size(kOwnDimensions));
    DCHECK(rows.size() >= kOwn);
    const u32 there = static_cast<u32>(rows.size());
    if (there > kMostDimensions) {
        err = "the data packs bring " + std::to_string(there - kOwn) + " dimensions, and this server runs no more than " +
              std::to_string(kMostDimensions) + ", the overworld, the nether and the end among them";
        return false;
    }
    if (kOwn + kept.size() > kMostEver) {
        err = "data packs have brought " + std::to_string(kept.size()) +
              " dimensions into this world, with those that are gone: its files can tell no more than " +
              std::to_string(kMostEver - kOwn) + " apart";
        return false;
    }
    // The names first, those that are gone behind: whatever points into one of them stays where it is.
    std::vector<std::string> names;
    names.reserve(kOwn + kept.size());
    for (const DimensionRow& row : rows) names.emplace_back(row.name);
    for (const std::string& name : kept)
        if (std::ranges::find(names, name) == names.end()) names.push_back(name);
    std::vector<std::string> folders, threads;
    folders.reserve(names.size()), threads.reserve(names.size());
    for (u32 i = 0; i < names.size(); ++i) {
        // (One that is gone is not looked for: it may be called what it likes.)
        folders.push_back(folder_of(names[i]));
        if (folders.back().empty() && i < there) {
            err = "a dimension cannot be called " + names[i] + ": there is no folder of that name to keep it in";
            return false;
        }
        threads.push_back(i < there ? thread_of(folders.back(), i, threads) : std::string());
    }
    const std::span<const std::string> its_name = out.hold(std::move(names)), its_folder = out.hold(std::move(folders)),
                                       its_thread = out.hold(std::move(threads));
    rows.resize(its_name.size(),
                DimensionRow{{}, {}, "", proto::reg::dimension_type::kOverworld, DimensionRow::kWorld, 0, 0, 0, 0});
    for (u32 i = 0; i < rows.size(); ++i) {
        DimensionRow& row = rows[i];
        row.name = its_name[i], row.path = its_folder[i], row.thread = its_thread[i].c_str();
        const auto number = std::ranges::find(kept, its_name[i]);
        DCHECK(i < kOwn || number != kept.end());  // (whoever adds one has had it numbered: server/packs/numbers.cpp)
        row.in_file = static_cast<u8>(i < kOwn ? i : kOwn + static_cast<u32>(number - kept.begin()));
    }
    out.take(kDimensions, std::move(rows));
    out.set(dimensions_there, there);
    return true;
}

}  // namespace server
