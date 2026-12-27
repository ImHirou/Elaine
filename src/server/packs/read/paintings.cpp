// SPDX-License-Identifier: GPL-3.0-or-later
// The pictures: `painting_variant/*.json` (PaintingVariant.DIRECT_CODEC), as rows by their number - how large each is, and
// whether a painting that is hung may come out as it (#placeable: PaintingVariantTags). What it shows is the client's.
#include <algorithm>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace server::packs {

void read_paintings(const Reading& r, Once& out) {
    namespace painting = proto::gen::painting;
    constexpr std::string_view kFolder = "painting_variant";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& pictures = r.numbers.of(kFolder);
    // (One whose file is wrong is a block large: what hangs as it needs no more wall than any.)
    std::vector<painting::Variant> rows = r.rows<painting::Variant>(kFolder, painting::jar::kVariants, {1, 1, false});
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record picture(r, e, why);
        const i32 width = picture.whole("width", 1, 16), height = picture.whole("height", 1, 16);
        picture.id("asset_id");
        picture.shown_text_or_none("title"), picture.shown_text_or_none("author");
        if (!picture.good()) return false;
        painting::Variant& row = rows[pictures.find(e.id)];
        row.width = static_cast<u8>(width), row.height = static_cast<u8>(height);
        return true;
    });
    r.not_empty(kFolder);
    const proto::Tags::Tag* const placeable = r.tags().find("minecraft:painting_variant", "minecraft:placeable");
    for (painting::Variant& row : rows) row.placeable = false;
    if (placeable)
        for (const u32 number : placeable->members)
            if (number < rows.size()) rows[number].placeable = true;
    out.rows.take(painting::kVariants, std::move(rows));
}

}  // namespace server::packs
