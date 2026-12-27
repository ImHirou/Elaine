// SPDX-License-Identifier: GPL-3.0-or-later
// What the game asks of a tag with every tick - is this block a fence, what burns, whom does that arrow leave alone - are bits of
// the program's tables, made of the jar's tags (tools/mcgen/gen_tags.py). With a data pack's they are made again here, by the
// same steps: docs/conventions/data-packs.md, "Tags".
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "base/live.hpp"
#include "base/types.hpp"

namespace proto {
class Tags;
}

namespace server::packs {

struct Library;

// Library::tables of the library that has these tags (null: the jar's), behind `last` (null: there is none before it): every
// cell, set and word that has another value than with the jar's. Null: none has; the last one's object, where the tags are the
// same. The tables are read for what no tag says of a cell - which is what the start has left there, whoever is in force.
std::shared_ptr<const base::LiveRows> tables_of(const proto::Tags* tags, const Library* last);

// The tags that the components every item has by itself are made of with each reload, of which there is none any more: with one
// of those missing a `/reload` fails (DataComponentInitializers: "Missing tag"). By registry and name.
std::vector<std::string> missing_for_items(const proto::Tags& tags);

// For tests: what of the tables, as they lie now, is not what these tags say - a table by its name, a set and a copy by the
// tag's.
std::vector<std::string> not_as(const proto::Tags& tags);

}  // namespace server::packs
