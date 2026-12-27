// SPDX-License-Identifier: GPL-3.0-or-later
// worldgen/block_state_provider/ (BlockStateProvider.DIRECT_CODEC, 26.3): which block stands at a place, for whoever names one -
// a feature, what an axe makes of a block. Whoever does reads its file (read_state_provider); here each is read once for what is
// wrong with it, and for what a client is told, which knows the registry.
#include <string>

#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"
#include "server/packs/state_provider.hpp"

namespace server::packs {

void read_state_providers(const Reading& r, Once&) {
    constexpr std::string_view kFolder = "worldgen/block_state_provider";
    if (!r.wants(kFolder)) return;
    r.each(kFolder, [&](const Element& e, std::string& why) {
        StateProvider its;
        // (A state by its name alone is one that is written out, and not another of the registry: only a holder may name that.)
        if (!read_written_state_provider(r, {e.json, e.tag}, why, its)) return false;
        if (!e.said) return true;
        // As it stands: what of a provider a client has another number of is a mistake.
        if (!same_to_a_client(e.tag, why)) return false;
        base::ByteBuf said;
        nbt::Writer w(said);
        w.root(e.tag.type), w.put_raw(e.tag.bytes());
        e.says({said.data, said.len});
        return true;
    });
}

}  // namespace server::packs
