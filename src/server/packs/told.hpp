// SPDX-License-Identifier: GPL-3.0-or-later
// What a client is told of the entries that data packs bring to a registry (RegistrySynchronization.packRegistry), as it is
// configured - docs/conventions/data-packs.md, "What a client is told".
//
// A client has the jar's entries in its own copy of the game and is told their names. Of what a pack has brought, or put in the
// place of one of the jar's, it is told what stands in the file: the tag of its JSON, which a client's codecs read as the
// server's do (they pass over a field they do not know). **An entry that a client cannot read throws out everybody who joins**,
// so nothing is told but what a reader here has read whole and found right - whether or not the server has a use for it -, and
// that comes here by itself: Reading::each hands it over. What only a server reads of it is left out (told.cpp: kServersOwn).
#pragma once

#include <string>
#include <string_view>

#include "nbt/nbt.hpp"
#include "proto/static_data.hpp"

namespace server::packs {

class Told {
  public:
    // What stands in a pack's file of a registry, once its reader has found nothing wrong with it. (Of a registry that no client
    // is told of nothing is kept.)
    void keep(std::string_view folder, std::string_view id, nbt::Tag what);
    // All of it, and something for each entry whose file is wrong, which has its number all the same (server/packs/numbers.hpp)
    // and may be on a stack that a client is shown: it is what the first of the jar's is in that registry, by its own identifier.
    // False, with `err`: there is no such thing to say.
    bool all(proto::ToldEntries& out, std::string& err);

  private:
    proto::ToldEntries kept_;
};

}  // namespace server::packs
