// SPDX-License-Identifier: GPL-3.0-or-later
// The structure templates that packs have (StructureTemplateManager.onResourceManagerReload, ResourceManagerTemplateSource) -
// server/packs/templates.hpp. They are listed; each is read when somebody first asks for it.
#include "server/packs/templates.hpp"
#include "server/packs/read/readers.hpp"

namespace server::packs {

void read_templates(const Reading& r, Library& out) { out.templates = read_templates(r.files); }

}  // namespace server::packs
