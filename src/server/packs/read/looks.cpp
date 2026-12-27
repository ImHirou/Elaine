// SPDX-License-Identifier: GPL-3.0-or-later
// What a client draws and a server has by its number alone: the patterns and materials of an armor's trim, those of a banner and
// of a decorated pot - `trim_pattern/`, `trim_material/`, `banner_pattern/`, `decorated_pot_pattern/` (the DIRECT_CODEC of
// TrimPattern, TrimMaterial, BannerPattern; DecoratedPotPattern.CODEC). Nothing here asks what stands in them; each is read whole
// for the client that is told of it (server/packs/told.hpp).
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

void read_looks(const Reading& r, Once&) {
    const auto all = [&](std::string_view folder, auto&& fields) {
        if (!r.wants(folder)) return;
        r.each(folder, [&](const Element& e, std::string& why) {
            Record its(r, e, why);
            fields(its);
            return its.good();
        });
    };
    all("trim_pattern", [](Record& its) {
        its.id("asset_id");
        its.shown_text("description");
        its.flag_always("decal", false);
    });
    all("trim_material", [](Record& its) {
        its.id("palette_id");
        its.shown_text("description");
    });
    all("banner_pattern", [](Record& its) {
        its.id("asset_id");
        its.text("translation_key");
    });
    all("decorated_pot_pattern", [](Record& its) { its.id("asset_id"); });
}

}  // namespace server::packs
