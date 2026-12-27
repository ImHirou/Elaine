// SPDX-License-Identifier: GPL-3.0-or-later
// A structure template out of a file - a pack's, the world's own - in the form that world generation places one in
// (worldgen/template_view.hpp): what tools/mcgen/gen_templates.py makes of the jar's, made of any other's as the server runs.
#pragma once

#include <memory>
#include <string>

#include "worldgen/template.hpp"
#include "worldgen/template_view.hpp"

namespace server {

// None, with `why`: it has more names than the rows can count, or comes to more than `most` bytes. (A file says a palette in a
// few bytes, and each is all of its blocks once more.) It asks nothing of a game or of a thread, and what comes of it is a
// function of `from` alone. Its jigsaws are not turned yet: worldgen::turn_jigsaws.
std::unique_ptr<worldgen::LoadedTemplate> load_template(const worldgen::LooseTemplate& from, std::string& why,
                                                        u64 most = ~u64{0});

}  // namespace server
