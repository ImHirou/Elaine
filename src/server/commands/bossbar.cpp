// SPDX-License-Identifier: GPL-3.0-or-later
// /bossbar (BossBarCommands), and the bars it makes as this game's players see them (CustomBossEvents, CustomBossEvent).
//
// The bars are data that every game has a copy of (server/custom_bars.hpp). What a command writes it writes into this
// game's copy, which is what it reads and answers by; then it tells the hub, which passes the word on to every game
// (server/setting.hpp). A game that has written or heard a word does the same with it (bar_changed): each bar of the
// copy is a BossBar here, whose players are those of this game's that the bar names, and the setters of that tell
// them what is another than it was.
//
// Who is on its way between two games is told by neither: what its client had of the bars goes with it (bars_seen),
// and where it arrives it is told what is otherwise by then (follow_bars). Nothing else is said of a bar when a player
// changes its dimension or comes back from death - vanilla says nothing either (ServerBossEvent keeps the player,
// PlayerList.respawn's new one is equal to it by its id), and a client keeps its bars (BossHealthOverlay.reset is
// Hud.onDisconnected's alone).
#include <algorithm>
#include <cstring>
#include <unordered_map>

#include "base/log.hpp"
#include "crypto/auth.hpp"
#include "server/custom_bars.hpp"
#include "server/game.hpp"
#include "server/records/scores.hpp"
#include "text/component.hpp"

namespace server {

using namespace proto;
using proto::cb::BossEvent;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// CustomBossEvent.getDisplayName: the name in brackets, in the bar's colour (BossBarColor.getFormatting), with its id.
Text bar_display_name(const CustomBar& bar) {
    static constexpr Color kFormatting[] = {Color::kRed,    Color::kBlue,     Color::kDarkRed, Color::kGreen,
                                            Color::kYellow, Color::kDarkBlue, Color::kWhite};
    return tr("chat.square_brackets")
        .arg(Text::encoded(bar.name))
        .color(kFormatting[bar.color])
        .hover_text(Text::literal(bar.id))
        .insertion(bar.id);
}

// ComponentUtils.formatList: the one, or all of them with grey commas between.
Text format_list(std::vector<Text> each) {
    if (each.size() == 1) return std::move(each[0]);
    Text all;
    for (usize i = 0; i < each.size(); ++i) {
        if (i) all.append(Text::literal(", ").color(Color::kGray));
        all.append(std::move(each[i]));
    }
    return all;
}

}  // namespace

// ---------------------------------------------------------------------------- the bars, as this game shows them

// What the world was opened with. A name is a tag until here: whether it is a component is asked by a thread that reads
// components (text::transcode). One that is none - somebody wrote world.json by hand - is the bar's id.
void Game::load_bars(const CustomBars& kept) {
    custom_bars_ = kept;
    custom_bars_.each([&](CustomBar& bar) {
        nbt::Doc doc;
        base::ByteBuf name;
        if (bar.name.size() > CustomBars::kMostName ||
            doc.parse(bar.name, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
            text::transcode(doc.root(), name) != text::Result::kOk) {
            LOG_WARN("the boss bar %s has a name that is no text this server reads: it is shown by its id", bar.id.c_str());
            name.clear();
            Text::literal(bar.id).encode(name);
        }
        bar.name.assign(name.data, name.data + name.len);
    });
}

// The bar as it is shown here: made of the copy, which nobody sees yet, when it is first asked for.
BossBar& Game::shown_of(const CustomBar& bar) {
    std::unique_ptr<BossBar>& made = custom_shown_[bar.uuid];
    if (made) return *made;
    made = std::make_unique<BossBar>();
    BossBar& shown = *made;
    shown.id = bar.uuid;
    shown.name = bar.name;
    shown.progress = bar.progress();
    shown.color = bar.color, shown.overlay = bar.overlay;
    shown.darkens_screen = bar.darkens_screen, shown.plays_music = bar.plays_music, shown.makes_fog = bar.makes_fog;
    shown.visible = bar.visible;
    shown.everywhere = true;
    return shown;
}

// A bar is no more, or another has its id: "bossBar.removeAllPlayers()".
void Game::bar_gone(const Uuid& uuid) {
    const auto at = custom_shown_.find(uuid);
    if (at == custom_shown_.end()) return;
    bar_remove_all(*at->second);
    custom_shown_.erase(at);
}

// Something of `bar` is written into the copy: who sees it is told.
void Game::bar_changed(const CustomBar& bar, Setting what) {
    BossBar& shown = shown_of(bar);
    switch (what) {
        case Setting::kBossBarName: bar_name(shown, bar.name); break;
        case Setting::kBossBarColor:
        case Setting::kBossBarStyle: bar_style(shown, bar.color, bar.overlay); break;
        case Setting::kBossBarValue:
        case Setting::kBossBarMax: bar_progress(shown, bar.progress()); break;
        case Setting::kBossBarVisible: bar_visible(shown, bar.visible); break;
        case Setting::kBossBarPlayers:  // CustomBossEvent.setPlayers: who is none any more, then who is new
            for (u32 pi = 0; pi < players_.size(); ++pi)
                if (!bar.has(players_[pi].uuid)) bar_remove(shown, pi);
            for (u32 pi = 0; pi < players_.size(); ++pi)
                if (bar.has(players_[pi].uuid)) bar_add(shown, pi);
            break;
        default: break;  // (kBossBar: a new one, which nobody sees)
    }
}

// The hub's word of a bar (MailKind::kBar): another game's, or this game's own come back - as of a setting (hear_setting).
void Game::hear_bar(std::span<const u8> record) {
    SetHeader h;
    if (record.size() < sizeof h) return;
    std::memcpy(&h, record.data(), sizeof h);
    if (!unheard_.heard(h.setting, h.key_hi, h.key_lo, h.from == owner_)) return;
    Uuid gone{};
    const CustomBar* bar = custom_bars_.apply(h.setting, {h.key_hi, h.key_lo}, record.subspan(sizeof h), &gone);
    if (h.setting == Setting::kBossBar) bar_gone(gone);
    if (bar) bar_changed(*bar, h.setting);
}

// ...and this game's own, which is in its copy already.
void Game::tell_bar(Setting what, const Uuid& key, std::span<const u8> value) {
    SetHeader h{};
    h.setting = what;
    h.from = static_cast<u8>(owner_);
    h.key_hi = key.hi, h.key_lo = key.lo;
    box_.send(kHub, MailKind::kBar, word_with(h, value));
    unheard_.changed(what, key.hi, key.lo);
}
void Game::write_bar(CustomBar& bar, Setting what, i64 number) {
    bar_changed(bar, what);
    tell_bar(what, bar.uuid, {reinterpret_cast<const u8*>(&number), sizeof number});
}

// CustomBossEvents.onPlayerConnect: somebody joined, whom these bars were shown to when it left.
void Game::bars_for(u32 pi) {
    if (custom_bars_.size() == 0) return;
    for (const CustomBar* bar : custom_bars_.in_order(&players_[pi].uuid)) bar_add(shown_of(*bar), pi);
}

// It leaves for another dimension: what its client has of the bars that go with it - and it is a player of none here.
void Game::bars_seen(u32 pi, std::vector<BarSeen>& out) {
    for (usize i = shown_bars_.size(); i-- > 0;) {
        BossBar& bar = *shown_bars_[i];
        if (!bar.everywhere || !bar_parts(bar, pi) || !bar.visible) continue;
        out.push_back({bar.id, bar.name, bar.progress, bar.color, bar.overlay, bar_properties_of(bar)});
    }
}

// ...and is here, or back: a player of its bars again, and told what they are now and were not when it left.
void Game::follow_bars(u32 pi, std::span<const BarSeen> seen, base::ByteBuf& to) {
    if (seen.empty() && custom_bars_.size() == 0) return;
    const i32 threshold = players_[pi].threshold;
    const Uuid who = players_[pi].uuid;
    std::unordered_map<Uuid, const BarSeen*, UuidHash> had;
    for (const BarSeen& s : seen) {
        const CustomBar* bar = custom_bars_.find(s.id);
        if (bar && bar->visible && bar->has(who))
            had[s.id] = &s;
        else
            try_write_packet(to, threshold, BossEvent{s.id, BossEvent::kRemove, {}});
    }
    for (const CustomBar* one : custom_bars_.in_order(&who)) {
        BossBar& bar = shown_of(*one);
        bar_joins(bar, pi);
        if (!bar.visible) continue;
        const auto say = [&](BossEvent::Operation what) { try_write_packet(to, threshold, bar_event(bar, what)); };
        const auto at = had.find(bar.id);
        if (at == had.end()) {
            say(BossEvent::kAdd);
            continue;
        }
        const BarSeen& was = *at->second;
        if (was.progress != bar.progress) say(BossEvent::kProgress);
        if (was.name != bar.name) say(BossEvent::kName);
        if (was.color != bar.color || was.overlay != bar.overlay) say(BossEvent::kStyle);
        if (was.properties != bar_properties_of(bar)) say(BossEvent::kProperties);
    }
}

// SUGGEST_BOSS_BAR: "suggestResource(getCustomBossEvents().getIds(), b)"
void Game::suggest_bars(std::string_view typed, std::vector<std::string>& out) const {
    custom_bars_.each([&](const CustomBar& bar) {
        if (cmd::suggests_resource(typed, bar.id)) out.push_back(bar.id);
    });
}

// ---------------------------------------------------------------------------- the command

// CustomBossEvent.getPlayers, by their names: whoever of its players is online, in whichever dimension. (A HashSet of players,
// whose hashCode is their network id.)
std::vector<Text> Game::bar_players_online(const CustomBar& bar) const {
    std::vector<u32> ids;
    std::vector<Text> names;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!bar.has(players_[pi].uuid)) continue;
        ids.push_back(ents_.net_id(pi));
        names.push_back(display_name(pi));
    }
    others_.each_seat([&](u32 seat, const Roster::Row& row) {
        if (!bar.has(row.uuid)) return;
        ids.push_back(seat + 1);
        names.push_back(player_display_name(row.name, row.uuid));
    });
    std::vector<Text> out;
    for (const u32 i : hash_map_order(ids, ids.size())) out.push_back(std::move(names[i]));
    return out;
}

// `bossbar add | remove | list | set | get`: BossBarCommands, a method of its for each - what it asks, what it does, what
// it says, what it returns. (Of /execute there is no `store ... bossbar`: `store` is not here.)
i32 Game::run_bossbar(cmd::Invocation& in) {
    const std::string_view what = in.steps[1].name;
    if (what == "list") {  // listBars
        const i32 n = static_cast<i32>(custom_bars_.size());
        if (n == 0) {
            in.success(tr("commands.bossbar.list.bars.none"), false);
            return 0;
        }
        std::vector<Text> names;
        for (const CustomBar* bar : custom_bars_.in_order()) names.push_back(bar_display_name(*bar));
        in.success(tr("commands.bossbar.list.bars.some").arg(n).arg(format_list(std::move(names))), false);
        return n;
    }
    const std::string& id = in.value("id")->text;
    CustomBar* bar = custom_bars_.find(id);
    // (What is no name here: one of more than CustomBars::kMostName bytes.)
    const auto refused = [&](const std::vector<u8>& name) {
        if (name.size() <= CustomBars::kMostName) return false;
        in.fail(Text::literal("That name is too large for this server"));
        return true;
    };
    if (what == "add") {       // createBar
        std::vector<u8> name;  // (asked before whether there is one of that id)
        if (!Scores::resolved(in, "name", name)) return 0;
        if (bar) return in.fail(tr("commands.bossbar.create.failed").arg(id));
        if (refused(name)) return 0;
        CustomBar made;
        made.id = id;
        made.uuid = crypto::random_uuid();
        made.name = name;
        const CustomBar& now = custom_bars_.put(std::move(made));
        tell_bar(Setting::kBossBar, CustomBars::key_of(id), CustomBars::made(now));
        in.success(tr("commands.bossbar.create.success").arg(bar_display_name(now)));
        return static_cast<i32>(custom_bars_.size());
    }
    if (!bar) return in.fail(tr("commands.bossbar.unknown").arg(id));  // getBossBar
    if (what == "remove") {                                            // removeBar
        const Text shown = bar_display_name(*bar);
        const Uuid uuid = bar->uuid;
        custom_bars_.take(id);
        bar_gone(uuid);
        tell_bar(Setting::kBossBar, CustomBars::key_of(id), CustomBars::gone(id));
        in.success(tr("commands.bossbar.remove.success").arg(shown));
        return static_cast<i32>(custom_bars_.size());
    }
    const std::string_view of = in.steps[3].name;
    if (what == "get") {
        if (of == "value" || of == "max") {
            const i32 n = of == "value" ? bar->value : bar->max;
            in.success(
                tr(of == "value" ? "commands.bossbar.get.value" : "commands.bossbar.get.max").arg(bar_display_name(*bar)).arg(n));
            return n;
        }
        if (of == "visible") {
            in.success(tr(bar->visible ? "commands.bossbar.get.visible.visible" : "commands.bossbar.get.visible.hidden")
                           .arg(bar_display_name(*bar)));
            return bar->visible;
        }
        std::vector<Text> players = bar_players_online(*bar);
        const i32 n = static_cast<i32>(players.size());
        if (n == 0)
            in.success(tr("commands.bossbar.get.players.none").arg(bar_display_name(*bar)));
        else
            in.success(
                tr("commands.bossbar.get.players.some").arg(bar_display_name(*bar)).arg(n).arg(format_list(std::move(players))));
        return n;
    }
    // ---- set: what is that already is an error, before anything is written
    if (of == "name") {
        std::vector<u8> name;
        if (!Scores::resolved(in, "name", name)) return 0;
        if (bar->name == name) return in.fail(tr("commands.bossbar.set.name.unchanged"));
        if (refused(name)) return 0;
        bar->name = name;
        bar_changed(*bar, Setting::kBossBarName);
        tell_bar(Setting::kBossBarName, bar->uuid, name);
        in.success(tr("commands.bossbar.set.name.success").arg(bar_display_name(*bar)));
        return 0;
    }
    if (of == "color" || of == "style") {
        const bool color = of == "color";
        const std::span<const std::string_view> names =
            color ? std::span(kBarColors) : std::span<const std::string_view>(kBarOverlays);
        const u8 to = static_cast<u8>(std::find(names.begin(), names.end(), in.steps[4].name) - names.begin());
        u8& now = color ? bar->color : bar->overlay;
        if (now == to)
            return in.fail(tr(color ? "commands.bossbar.set.color.unchanged" : "commands.bossbar.set.style.unchanged"));
        now = to;
        write_bar(*bar, color ? Setting::kBossBarColor : Setting::kBossBarStyle, to);
        in.success(
            tr(color ? "commands.bossbar.set.color.success" : "commands.bossbar.set.style.success").arg(bar_display_name(*bar)));
        return 0;
    }
    if (of == "value" || of == "max") {
        const bool value = of == "value";
        const i32 to = in.integer(of);
        i32& now = value ? bar->value : bar->max;
        if (now == to) return in.fail(tr(value ? "commands.bossbar.set.value.unchanged" : "commands.bossbar.set.max.unchanged"));
        now = to;
        write_bar(*bar, value ? Setting::kBossBarValue : Setting::kBossBarMax, to);
        in.success(tr(value ? "commands.bossbar.set.value.success" : "commands.bossbar.set.max.success")
                       .arg(bar_display_name(*bar))
                       .arg(to));
        return to;
    }
    if (of == "visible") {
        const bool to = in.boolean("visible");
        if (bar->visible == to)
            return in.fail(tr(to ? "commands.bossbar.set.visibility.unchanged.visible"
                                 : "commands.bossbar.set.visibility.unchanged.hidden"));
        bar->visible = to;
        write_bar(*bar, Setting::kBossBarVisible, to);
        in.success(tr(to ? "commands.bossbar.set.visible.success.visible" : "commands.bossbar.set.visible.success.hidden")
                       .arg(bar_display_name(*bar)));
        return 0;
    }
    // setPlayers(EntityArgument.getOptionalPlayers(c, "targets")): whom the selector names, in every dimension - they are read
    // here and acted on nowhere (selectors_of) -, and nobody where it names nobody or there is none.
    std::vector<Uuid> players;
    std::vector<Text> names;
    if (const cmd::Value* targets = in.value("targets")) {
        cmd::NamedList here;
        const cmd::NamedList* list = in.named_for(targets->selector);
        if (!list) {
            name_here(targets->selector, in.source, true, here);
            name_listed(targets->selector, in.source, here);
            choose(targets->selector, in.source, true, here);
            list = &here;
        }
        for (const cmd::Named& n : list->all) {
            players.push_back(n.uuid);
            names.push_back(Text::encoded(n.shown));
        }
    }
    sort_players(players);
    if (players == bar->players) return in.fail(tr("commands.bossbar.set.players.unchanged"));
    bar->players = std::move(players);
    bar_changed(*bar, Setting::kBossBarPlayers);
    tell_bar(Setting::kBossBarPlayers, bar->uuid,
             {reinterpret_cast<const u8*>(bar->players.data()), bar->players.size() * sizeof(Uuid)});
    const i32 n = static_cast<i32>(names.size());
    if (n == 0)
        in.success(tr("commands.bossbar.set.players.success.none").arg(bar_display_name(*bar)));
    else
        in.success(tr("commands.bossbar.set.players.success.some")
                       .arg(bar_display_name(*bar))
                       .arg(n)
                       .arg(format_list(std::move(names))));
    return n;
}

}  // namespace server
