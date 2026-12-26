// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/data_access.hpp"

namespace server {

bool Game::DataAccess::get(Game& g, const DataTarget& target, base::ByteBuf& out, text::Text& why) {
    switch (target.kind) {
        case DataTarget::kBlock:
            if (g.save_block_entity(target.pos.x, target.pos.y, target.pos.z, out) == Saved::kOk) return true;
            why = text::Text::translatable("commands.data.block.invalid");
            return false;
        case DataTarget::kEntity:
            if (const u32 row = g.ents_.by_slot(target.slot); row != kNone && g.save_entity(row, out) == Saved::kOk) return true;
            why = text::Text::translatable("argument.entity.notfound.entity");
            return false;
        default: {  // CommandStorage.get: of a storage nobody wrote to, an empty compound - and nothing writes one here yet
            const u8 empty[] = {nbt::kCompound, nbt::kEnd};
            out.append(empty, sizeof empty);
            return true;
        }
    }
}

bool Game::DataAccess::set(Game&, const DataTarget&, nbt::Tag, text::Text& why) {
    why = text::Text::literal("Data is not written here yet");
    return false;
}

bool Game::DataAccess::read(Game& g, const DataTarget& target, const nbt::Path* path, Want, DataRead& out, text::Text& why) {
    out.found.clear();
    out.missing.clear();
    out.count = 0;
    out.bytes_.clear();
    if (!get(g, target, out.bytes_, why)) return false;
    if (out.doc_.parse({out.bytes_.data, out.bytes_.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
        why = text::Text::literal("The saved tag could not be read");
        return false;
    }
    std::string_view missing;
    if (!path)
        out.found.push_back(out.doc_.root());
    else if (!nbt::find(*path, out.doc_.root(), out.found, missing))
        out.found.clear(), out.missing = missing;
    out.count = static_cast<u32>(out.found.size());
    return true;
}

void Game::DataAccess::store(Game&, const DataTarget&, const nbt::Path&, nbt::Tag) {}

}  // namespace server
