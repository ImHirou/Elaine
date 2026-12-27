// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/config_burst.hpp"

#include "server/packs/library.hpp"

namespace server::packs {

std::shared_ptr<const ConfigBurst::Told> ConfigBurst::made(const Library& library, std::string& err) const {
    static const proto::ToldEntries kNothing;
    auto out = std::make_shared<Told>();
    out->tags = library.parts.tags;
    if (!proto::build_config_burst(out->frames, threshold_, brought_ ? *brought_ : kNothing, library.tags.get(), err))
        return nullptr;
    return out;
}

}  // namespace server::packs
