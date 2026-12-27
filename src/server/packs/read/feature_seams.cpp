// SPDX-License-Identifier: GPL-3.0-or-later
// What features ask of the readers of structures (feature_rows.hpp), as long as those are not here: of the jar's alone.
#include <yyjson.h>

#include <iterator>

#include "server/packs/read/feature_rows.hpp"
#include "worldgen/template.hpp"

namespace server::packs {

u32 template_row(const Reading&, Once&, std::string_view id) {
    const u32 row = worldgen::find_template(id);
    return row != ~0u ? row : 0;
}
ft::ProcessorList processors_of(const Reading& r, Once&, Record& in, std::string_view key) {
    // (One feature of the jar's has its list written out, the desert's well.)
    if (yyjson_val* const said = in.json(key); yyjson_is_arr(said) || yyjson_is_obj(said)) {
        const auto own = r.files.stack("minecraft", "worldgen/feature/desert_well.json");
        Reading::Buffers buffers;
        if (std::string why; !own.empty() && r.files.own(own.front()) && r.read(own.front(), buffers, why))
            if (yyjson_equals(said, yyjson_ptr_get(buffers.json.root(), "/features/1/feature/processors")))
                for (const ft::TemplateFeature& its : ft::jar::kTemplateFeatures)
                    if (its.processor_count != 0) return {its.processors, its.processor_count};
        in.no("not here yet: a list of processors of a data pack (" + std::string(key) + ")");
        return {0, 0};
    }
    const std::string name = in.id(key);
    for (const ft::NamedProcessors& its : ft::kNamedProcessors)
        if (in.good() && its.name == name) return its.list;
    in.no("not here yet: a list of processors of a data pack (" + std::string(key) + ")");
    return {0, 0};
}

}  // namespace server::packs
