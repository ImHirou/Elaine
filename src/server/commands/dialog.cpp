// SPDX-License-Identifier: GPL-3.0-or-later
// /dialog (DialogCommand): a screen that a client shows (item/dialog.hpp says what one is), and that it shows no more. Nothing of
// it is kept: a client that has one open does with it what the dialog says - it runs a command as if its player had typed it
// (and asks the player first, where the tree of commands says that not everybody may: the nodes' restricted flag), or sends
// custom_click_action (server/custom_click.hpp).
#include <memory>

#include "item/dialog.hpp"
#include "server/commands/shown.hpp"

namespace server {

using namespace proto;
using text::Text;

void Game::Shown::open_dialog(Game& g, u32 pi, nbt::Tag dialog) {
    std::vector<u8> written;
    i32 id = -1;
    if (dialog.type == nbt::kString)
        id = item::find_dialog(nbt::to_utf8(dialog.str()));
    else if (dialog.type == nbt::kCompound)
        written.push_back(nbt::kCompound), written.insert(written.end(), dialog.bytes().begin(), dialog.bytes().end());
    if (id < 0 && written.empty()) return;
    try_write_packet(g.out(pi), g.players_[pi].threshold, cb::ShowDialog{static_cast<u32>(id), written});
}

Game::Shown::Deed Game::Shown::dialog(cmd::Invocation& in) {
    Game& g = in.game;
    const auto frame = std::make_shared<base::ByteBuf>();
    const bool show = in.steps[1].name == "show";
    Deed deed;
    if (show) {
        const cmd::Value& dialog = *in.value("dialog");
        const cb::ShowDialog packet{static_cast<u32>(dialog.integer), dialog.tag};
        deed.each = [&g, &in, frame, packet](u32 pi) {  // ServerPlayer.openDialog
            if (send_same(g, pi, packet, *frame)) return Did::kIt;
            in.fail(Text::literal("That dialog is too large to send"));
            return Did::kFailed;
        };
    } else {
        deed.each = [&g, frame](u32 pi) { return send_same(g, pi, cb::ClearDialog{}, *frame) ? Did::kIt : Did::kNothing; };
    }
    const std::string key = show ? "commands.dialog.show" : "commands.dialog.clear";
    deed.single = [key](Text name) { return Text::translatable(key + ".single").arg(std::move(name)); };
    deed.multiple = [key](u32 all) { return Text::translatable(key + ".multiple").arg(all); };
    return deed;
}

}  // namespace server
