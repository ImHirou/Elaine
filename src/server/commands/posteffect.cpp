// SPDX-License-Identifier: GPL-3.0-or-later
// /posteffect (PostEffectCommand, 26.3), and the post effects of a player: shaders that its client draws its picture through,
// by their names in its resource packs - what there is of them a server does not know, and any identifier is one to it.
//
// ServerPlayer has them as a list that nothing but the command changes. It is kept in its file (post_effects), goes with it to
// another dimension and is still there when it comes back from death; and its client is told the whole of it: as it joins, as it
// is in a new level, as it comes back - each time, though there be none -, and with the end of a tick in which it has changed.
#include <algorithm>

#include "server/commands/shown.hpp"

namespace server {

using namespace proto;
using text::Text;

namespace {

// Vanilla has no bound. All of them go out in one packet, whenever one is added, and into the player's file: here their names
// come to so many bytes at the most, each with the comma and the blank that `list` puts between them - all of that is one string,
// which has no room for more -, and one that would be too much is not added.
constexpr usize kMostBytes = 1u << 16;

}  // namespace

// ServerPlayer.sendPostEffects
void Game::send_post_effects(u32 pi) {
    Player& p = players_[pi];
    p.post_effects_dirty = false;
    send(pi, cb::PostEffects{p.post_effects});
}

// ServerPlayer.tick ends with it. (Who is out of the level has no ticks: it is told when it is back, or where it goes.)
void Game::tell_post_effects() {
    post_effects_changed_ = false;
    for (u32 pi = 0, n = static_cast<u32>(players_.size()); pi < n; ++pi) {
        if (LIKELY(!players_[pi].post_effects_dirty)) continue;
        if ((ents_.flags[pi] & entity::flag::kGone) || (dirty_[pi] & kLeaving))
            post_effects_changed_ = true;
        else
            send_post_effects(pi);
    }
}

Game::Shown::Deed Game::Shown::post_effect(cmd::Invocation& in) {
    Game& g = in.game;
    const std::string_view what = in.steps[1].name;
    const auto changed = [&g](u32 pi) {
        g.players_[pi].post_effects_dirty = g.post_effects_changed_ = true;
        return Did::kIt;
    };
    Deed deed;
    if (what == "clear") {
        deed.each = [&g, changed](u32 pi) {  // clearPostEffects
            std::vector<std::string>& effects = g.players_[pi].post_effects;
            if (effects.empty()) return Did::kNothing;
            effects.clear();
            return changed(pi);
        };
        deed.single = [](Text name) {
            return Text::translatable("commands.posteffect.clear.success.single").arg(std::move(name));
        };
        deed.multiple = [](u32 all) { return Text::translatable("commands.posteffect.clear.success.multiple").arg(all); };
        deed.failed = "commands.posteffect.clear.failed";
        return deed;
    }
    const std::string& effect = in.value("posteffect")->text;
    if (what == "add") {
        deed.each = [&g, changed, &effect](u32 pi) {  // addPostEffect
            std::vector<std::string>& effects = g.players_[pi].post_effects;
            if (std::find(effects.begin(), effects.end(), effect) != effects.end()) return Did::kNothing;
            usize bytes = effect.size() + 2;
            for (const std::string& e : effects) bytes += e.size() + 2;
            if (bytes > kMostBytes) return Did::kNothing;
            effects.push_back(effect);
            return changed(pi);
        };
        deed.failed = "commands.posteffect.add.failed";
    } else {
        deed.each = [&g, changed,
                     &effect](u32 pi) {  // removePostEffect: "this.postEffects.remove(postEffect)", the first of that name
            std::vector<std::string>& effects = g.players_[pi].post_effects;
            const auto at = std::find(effects.begin(), effects.end(), effect);
            if (at == effects.end()) return Did::kNothing;
            effects.erase(at);
            return changed(pi);
        };
        deed.failed = "commands.posteffect.remove.failed";
    }
    const std::string key = what == "add" ? "commands.posteffect.add.success" : "commands.posteffect.remove.success";
    deed.single = [key, &effect](Text name) { return Text::translatable(key + ".single").arg(effect).arg(std::move(name)); };
    deed.multiple = [key, &effect](u32 all) { return Text::translatable(key + ".multiple").arg(effect).arg(all); };
    return deed;
}

// listPostEffects
i32 Game::Shown::post_effects(cmd::Invocation& in, u32 pi) {
    const std::vector<std::string>& effects = in.game.players_[pi].post_effects;
    const i32 n = static_cast<i32>(effects.size());
    if (n == 0) {
        in.success(Text::translatable("commands.posteffect.list.empty").arg(in.game.display_name(pi)), false);
        return 0;
    }
    std::string names;
    for (const std::string& e : effects) {
        if (!names.empty()) names += ", ";
        names += e;
    }
    in.success(Text::translatable("commands.posteffect.list.success").arg(in.game.display_name(pi)).arg(n).arg(names), false);
    return n;
}

}  // namespace server
