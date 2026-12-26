// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/data_access.hpp"

namespace server {

bool Game::DataAccess::get(Game&, const DataTarget&, base::ByteBuf&, text::Text& why) {
    why = text::Text::literal("Data is not read here yet");
    return false;
}

bool Game::DataAccess::set(Game&, const DataTarget&, nbt::Tag, text::Text& why) {
    why = text::Text::literal("Data is not written here yet");
    return false;
}

}  // namespace server
