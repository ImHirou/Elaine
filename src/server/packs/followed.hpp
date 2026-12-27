// SPDX-License-Identifier: GPL-3.0-or-later
// What is read once, as the server starts, and becomes rows, and names tags in what it says: which biomes give an animal its
// coat, of which items a sulfur cube is what, which pictures are hung. In vanilla such a name is a HolderSet.Named, which a
// `/reload` fills anew; here what was read is read again, by the tags of now, and lies on what the start has made. (What is no
// rows, but a tree, goes by the tags in of_the_start.hpp.)
#pragma once

#include "base/live.hpp"
#include "server/packs/files.hpp"

namespace proto {
class Tags;
}

namespace server::packs {

struct Reading;

// OfTheStart::files, of the reading as the server starts: of the kinds that it has made rows of.
PackFiles::Texts kept_to_follow(const Reading& r);
// The rows of those kinds of which one of these tags says something else than when the rows were made: into `out`.
void follow_rows(const proto::Tags& tags, base::LiveRows& out);

}  // namespace server::packs
