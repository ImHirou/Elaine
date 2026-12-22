// SPDX-License-Identifier: GPL-3.0-or-later
// Boss bars: ServerBossEvent, and the packet its setters send (ClientboundBossEventPacket).
//
// Every setter asks whether the value is another than it was, writes it, and tells those who see the bar - what changed
// and no more, encoded once (ServerBossEvent.broadcast: "if (visible) for (ServerPlayer player : players)
// player.connection.send(packet)"). A client that is told of a bar it does not have fails over it
// (BossHealthOverlay: "events.get(id).setProgress(...)"), so nobody is told but those the bar was added to while it was
// visible - and whoever is shown one is off it when it goes: from the dimension (leave_bars), from the server
// (drop_from_bars).
#include <algorithm>

#include "server/game.hpp"

namespace server {

using namespace proto;
using proto::cb::BossEvent;

u8 Game::bar_properties_of(const BossBar& bar) {
    return static_cast<u8>((bar.darkens_screen ? BossEvent::kDarken : 0) | (bar.plays_music ? BossEvent::kMusic : 0) |
                           (bar.makes_fog ? BossEvent::kFog : 0));
}

BossEvent Game::bar_event(const BossBar& bar, u8 operation) {
    return {bar.id,
            static_cast<BossEvent::Operation>(operation),
            bar.name,
            bar.progress,
            bar.color,
            bar.overlay,
            bar_properties_of(bar)};
}

// To one player. (A name that no frame holds is a bar that is not shown, and one that is not there takes no change: the
// owner of a bar sees to it that its name is no such name.)
void Game::bar_send(const BossBar& bar, u32 pi, u8 operation) {
    try_write_packet(out(pi), players_[pi].threshold, bar_event(bar, operation));
}

// ServerBossEvent.broadcast
void Game::bar_tell(const BossBar& bar, u8 operation) {
    if (!bar.visible || bar.players.empty()) return;
    scratch_.clear();
    if (!try_write_packet(scratch_, s_.compression_threshold, bar_event(bar, operation))) return;
    for (const entity::Handle who : bar.players)
        if (const u32 pi = ents_.resolve(who); pi < players_.size()) out(pi).append(scratch_.data, scratch_.len);
}

// "if (players.add(player) && visible) player.connection.send(createAddPacket(this))". (One that is marked to go to another
// dimension is out of this one already: it is added to nothing here.)
void Game::bar_add(BossBar& bar, u32 pi) {
    if (dirty_[pi] & kLeaving) return;
    if (bar_joins(bar, pi) && bar.visible) bar_send(bar, pi, BossEvent::kAdd);
}

// It is one of the bar's players from here on, and is told nothing: false - it was.
bool Game::bar_joins(BossBar& bar, u32 pi) {
    const entity::Handle who = ents_.handle(pi);
    if (std::find(bar.players.begin(), bar.players.end(), who) != bar.players.end()) return false;
    if (bar.players.empty()) shown_bars_.push_back(&bar);
    bar.players.push_back(who);
    return true;
}

// ...and is none any more, told nothing: false - it was none.
bool Game::bar_parts(BossBar& bar, u32 pi) {
    const auto at = std::find(bar.players.begin(), bar.players.end(), ents_.handle(pi));
    if (at == bar.players.end()) return false;
    *at = bar.players.back();
    bar.players.pop_back();
    if (bar.players.empty()) std::erase(shown_bars_, &bar);
    return true;
}

// "if (players.remove(player) && visible) player.connection.send(createRemovePacket(getId()))"
void Game::bar_remove(BossBar& bar, u32 pi) {
    if (bar_parts(bar, pi) && bar.visible) bar_send(bar, pi, BossEvent::kRemove);
}

void Game::bar_remove_all(BossBar& bar) {
    if (bar.players.empty()) return;
    bar_tell(bar, BossEvent::kRemove);
    bar.players.clear();
    std::erase(shown_bars_, &bar);
}

// "if (progress != this.progress)", of floats: a NaN is another every time, and -0 is 0.
void Game::bar_progress(BossBar& bar, float progress) {
    if (progress == bar.progress) return;
    bar.progress = progress;
    bar_tell(bar, BossEvent::kProgress);
}

// "if (!Objects.equal(name, this.name))". (Equal components are equal bytes: text::transcode, text::Text::encode.)
void Game::bar_name(BossBar& bar, std::span<const u8> name) {
    if (std::equal(name.begin(), name.end(), bar.name.begin(), bar.name.end())) return;
    bar.name.assign(name.begin(), name.end());
    bar_tell(bar, BossEvent::kName);
}

// setColor, then setOverlay: each says both, so one that changes both is told twice.
void Game::bar_style(BossBar& bar, u8 color, u8 overlay) {
    if (color != bar.color) {
        bar.color = color;
        bar_tell(bar, BossEvent::kStyle);
    }
    if (overlay != bar.overlay) {
        bar.overlay = overlay;
        bar_tell(bar, BossEvent::kStyle);
    }
}

// setDarkenScreen, setPlayBossMusic, setCreateWorldFog: each says all three.
void Game::bar_properties(BossBar& bar, bool darkens_screen, bool plays_music, bool makes_fog) {
    const auto set = [&](bool& now, bool to) {
        if (now == to) return;
        now = to;
        bar_tell(bar, BossEvent::kProperties);
    };
    set(bar.darkens_screen, darkens_screen);
    set(bar.plays_music, plays_music);
    set(bar.makes_fog, makes_fog);
}

// setVisible: a bar that is seen again is added to its players' screens whole, one that is hidden is taken off them.
void Game::bar_visible(BossBar& bar, bool visible) {
    if (visible == bar.visible) return;
    bar.visible = true;  // (its players hear of either: they are told here, and not by broadcast)
    bar_tell(bar, visible ? BossEvent::kAdd : BossEvent::kRemove);
    bar.visible = visible;
}

// It goes to another dimension: off every bar that is this dimension's, and told so with the last bytes it is sent from here.
// (In vanilla whoever keeps such a bar finds that out later: EnderDragonFight.updatePlayers, every twentieth tick.)
void Game::leave_bars(u32 pi) {
    for (usize i = shown_bars_.size(); i-- > 0;)
        if (!shown_bars_[i]->everywhere) bar_remove(*shown_bars_[i], pi);
}

// Its row goes - it left the server, or is on its way: off every bar, and told nothing.
void Game::drop_from_bars(u32 pi) {
    for (usize i = shown_bars_.size(); i-- > 0;) bar_parts(*shown_bars_[i], pi);
}

}  // namespace server
