// SPDX-License-Identifier: GPL-3.0-or-later
// What a client is told of the entries that data packs bring to a registry (RegistrySynchronization.packRegistry), as it is
// configured - docs/conventions/data-packs.md, "What a client is told".
//
// A client has the jar's entries in its own copy of the game and is told their names. Of what a pack has brought, or put in the
// place of one of the jar's, it is told what vanilla tells: **what the registry's codec writes for what was read**, not what
// somebody typed. The Record that reads a file writes that as it goes (record.hpp), and Reading::each hands it over. **An entry
// that a client cannot take throws out everybody who joins**: so nothing is told but what a reader here has read whole and found
// right - whether or not the server has a use for it -, and what is more than a client reads of one tag is a mistake in its file.
// What only a server reads of it is left out (told.cpp: kServersOwn).
#pragma once

#include <span>
#include <string>
#include <string_view>

#include "base/types.hpp"
#include "proto/static_data.hpp"

namespace server::packs {

class Told {
  public:
    // What an entry of a registry that clients are told of is: a tag in the network form. False, with `why`: a client reads each
    // by itself, and no more of one than ByteBufCodecs.TAG lets it - NbtAccounter.defaultQuota(), 2 097 152 bytes as that counts
    // them (RegistrySynchronization.PackedRegistryEntry).
    bool keep(std::string_view folder, std::string_view id, std::span<const u8> what, std::string& why);
    // All of it, and something for each entry whose file is wrong, which has its number all the same (server/packs/numbers.hpp)
    // and may be on a stack that a client is shown: it is what the first of the jar's is in that registry, by its own identifier.
    // False, with `err`: there is no such thing to say.
    bool all(proto::ToldEntries& out, std::string& err);

  private:
    proto::ToldEntries kept_;
};

}  // namespace server::packs
