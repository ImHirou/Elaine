// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/access.hpp"

#include <algorithm>

#include "base/log.hpp"

namespace server {

using cmd::Invocation;
using text::Color;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// BanListEntry.getReasonMessage
Text reason_message(const Ban& ban) {
    return ban.has_reason ? Text::literal(kept_text(ban.reason)) : tr("multiplayer.disconnect.banned.reason.default");
}

// `by`: who bans, as a text has it (CommandSourceStack.getTextName).
Ban new_ban(std::string_view by, const Uuid& key, std::string_view who, const std::string* reason) {
    Ban ban;
    ban.key = key;
    ban.who = who;
    ban.source = kept_text(by);
    if (reason) ban.has_reason = true, ban.reason = kept_text(*reason);
    ban.created_ms = wall_ms();
    return ban;
}

}  // namespace

// ---------------------------------------------------------------------------- who is meant

// PlayerList.players, wherever each is: in its order.
std::vector<Game::Gate::Online> Game::Gate::online(Game& g) {
    std::vector<Online> all;
    for (u32 pi = 0; pi < g.players_.size(); ++pi) {
        const Player& p = g.players_[pi];
        all.push_back({p.listed_ns, g.ents_.slot[pi], p.uuid, p.address, p.name});
    }
    g.others_.each_seat([&](u32 seat, const Roster::Row& row) {
        // (Who is on its way here is in neither of the two for a loop, or in both.)
        if (g.ents_.find(row.uuid) < g.players_.size()) return;
        all.push_back({row.listed_ns, seat, row.uuid, row.address, row.name});
    });
    std::sort(all.begin(), all.end(),
              [](const Online& a, const Online& b) { return a.since != b.since ? a.since < b.since : a.seat < b.seat; });
    return all;
}

// UserNameToIdResolver.get, as far as it is known here: who had the name when it was last seen, who is here with it, and - in
// offline mode, where the case of a name makes another player of it - who is on one of the lists with it.
bool Game::Gate::known(Game& g, std::string_view name, Profile& out) {
    Names& names = g.shared_.names();
    if (names.cached(name, out)) return true;
    for (Online& p : online(g)) {
        if (!same_name(p.name, name)) continue;
        out = {p.uuid, std::move(p.name)};
        return true;
    }
    if (g.s_.authenticates()) return false;
    for (const Op& op : g.ops_)
        if (same_name(op.name, name)) return out = {op.uuid, op.name}, true;
    for (const Ban* ban : g.access_.bans.all())
        if (same_name(ban->who, name)) return out = {ban->key, ban->who}, true;
    for (const Allowed* a : g.access_.whitelist.all())
        if (same_name(a->who, name)) return out = {a->key, a->who}, true;
    return false;
}

bool Game::Gate::in_turn(const Game& g, const cmd::Parsed& parsed, usize first) {
    if (first >= parsed.steps.size()) return false;
    const std::string_view root = g.commands_.node_name(parsed.steps[first].node);
    for (const std::string_view one : {"ban", "ban-ip", "banlist", "pardon", "pardon-ip", "whitelist", "op", "deop"})
        if (root == one) return true;
    return false;
}

std::string_view Game::Gate::stranger(Game& g, const cmd::Parsed& parsed, usize first) {
    for (usize i = first; i < parsed.steps.size(); ++i) {
        const cmd::Parsed::Step& s = parsed.steps[i];
        if (!s.has_value || s.value.type != cmd::Type::kProfile || s.value.selector.uses_selector) continue;
        const std::string_view name = s.value.selector.name;
        Profile who;
        if (g.shared_.names().worth_asking(name) && !known(g, name, who)) return name;
    }
    return {};
}

bool Game::Gate::too_many(const Game& g, const Uuid& who) {
    const auto n = std::count_if(g.held_.begin(), g.held_.end(), [&](const Held& h) { return h.who == who; });
    return static_cast<usize>(n) >= (who == Uuid{} ? kMostOfConsole : kMostWaiting);
}

// In vanilla nothing comes between a line and its running: the server waits for Mojang. Here its player - who typed it, whoever
// `execute as` has run it - may be banned meanwhile, or no operator any more. One that has only gone is as good as one that is
// here: in vanilla the line was done before it could go. (The console stays what it is, and so does a command block, whose level
// is a setting's.)
bool Game::Gate::still_may(Game& g, Held& held) {
    cmd::Source& source = held.source;
    if (source.told != cmd::Source::kPlayer) return true;
    const Roster::Row* row = g.others_.who(held.who);
    const u32 pi = g.ents_.find(held.who);
    const bool here = pi < g.players_.size(), online = row || here;
    const std::string name = here ? g.players_[pi].name : row ? row->name : held.name;
    const auto dropped = [&](const char* why) {
        LOG_WARN("not done, for %s %s: /%s", name.c_str(), why, held.line.c_str());
        return false;
    };
    const i64 now = wall_ms();
    if (g.access_.banned(held.who, now) || g.access_.banned_address(held.address, now))
        return dropped("has been banned meanwhile");
    const u32 op = g.find_op(held.who);
    const u8 level = op == kNone ? u8{0} : g.ops_[op].level;  // MinecraftServer.getProfilePermissions
    if (level == 0 && !online) return dropped("has left, and is no operator any more");
    if (level < source.level) {
        // (With none left it is no command to its player, who is told so - as of one that is typed behind the `/deop`.)
        LOG_WARN("%s has fewer rights than when this was typed, and it is run with those: /%s", name.c_str(), held.line.c_str());
        source.level = level;
    }
    // Nobody is there to be told what comes of it: that goes where the console's goes - to the log, and to the operators, under
    // the name of who typed it. (One that is in another dimension by now is told there: Game::told_in.)
    if (!online) {
        LOG_INFO("%s typed this and has left since: /%s", name.c_str(), held.line.c_str());
        source.told = cmd::Source::kConsole;
        source.was_player = true;
    }
    if (source.entity == source.ear && g.entity_of(source) == kNone)
        source.entity = 0, source.is_player = false, source.name = name;
    return true;
}

// GameProfileArgument.getGameProfiles of "targets": the players a selector names (SelectorResult.getNames), or one profile by its
// name - which is a name whatever it looks like: a UUID is nobody's.
bool Game::Gate::profiles(Invocation& in, std::vector<Profile>& out) {
    Game& g = in.game;
    const cmd::Selector& sel = in.value("targets")->selector;
    if (sel.uses_selector) {
        cmd::NamedList here;
        const cmd::NamedList* list = in.named_for(sel);
        if (!list) {
            g.name_here(sel, in.source, true, here);
            g.name_listed(sel, in.source, here);
            g.choose(sel, in.source, true, here);
            list = &here;
        }
        std::unordered_map<Uuid, std::string, UuidHash> names;
        for (Online& p : online(g)) names.emplace(p.uuid, std::move(p.name));
        for (const cmd::Named& n : list->all)
            if (const auto at = names.find(n.uuid); at != names.end()) out.push_back({n.uuid, at->second});
        if (out.empty()) in.fail(tr("argument.entity.notfound.player"));
        return !out.empty();
    }
    const std::string name = kept_text(sel.name);
    Profile who;
    if (!known(g, name, who) && (name.empty() || name.size() > Names::kMostName || !g.shared_.names().offline(name, who))) {
        in.fail(tr("argument.player.unknown"));
        return false;
    }
    out.push_back(std::move(who));
    return true;
}

// ---------------------------------------------------------------------------- what is changed

void Game::Gate::put(Game& g, Setting which, Ban ban) {
    const Uuid key = ban.key;
    const std::vector<u8> word = ban_word(ban);
    g.access_.apply(which, key, word);
    g.tell_hub(which, word, key);
}
void Game::Gate::take(Game& g, Setting which, const Uuid& key) {
    const std::vector<u8> word = ban_word();
    g.access_.apply(which, key, word);
    g.tell_hub(which, word, key);
}

// "online.connection.disconnect(...)", of one who is in this dimension: the hub puts out who is in another.
void Game::Gate::put_out(Game& g, const Uuid& who, std::string_view key) {
    if (const u32 pi = g.ents_.find(who); pi < g.players_.size()) g.kick(pi, tr(key));
}

// MinecraftServer.kickUnlistedPlayers. (Who is an operator and not on the list is put out too, though it may come back.)
void Game::Gate::put_out_unlisted(Game& g) {
    if (!g.access_.enforce_whitelist || !g.access_.use_whitelist || g.whitelist_is_old_) return;
    std::vector<Uuid> out;
    for (const Player& p : g.players_)
        if (!g.access_.whitelist.find(p.uuid)) out.push_back(p.uuid);
    for (const Uuid& who : out) put_out(g, who, "multiplayer.disconnect.not_whitelisted");
}

// The hub has read whitelist.json again: the list whole. What this game has changed and the hub has not passed back stays as it
// is here - the hub's word of it is on its way, and is only counted when it comes (Unheard).
void Game::hear_whitelist(std::span<const u8> value) {
    // (One that was read before this game's own `/whitelist reload` reached the hub is not what that asked for.)
    if (!unheard_.on_the_way(Setting::kReloadWhitelist)) whitelist_is_old_ = false;
    std::vector<Allowed> all;
    if (!read_whitelist_word(value, all)) return;
    std::vector<Allowed> mine;
    for (const Allowed* a : access_.whitelist.all())
        if (unheard_.on_the_way(Setting::kWhitelisted, a->key.hi, a->key.lo)) mine.push_back(*a);
    access_.whitelist.clear();
    for (Allowed& a : all)
        if (!unheard_.on_the_way(Setting::kWhitelisted, a.key.hi, a.key.lo)) access_.whitelist.put(std::move(a));
    for (Allowed& a : mine) access_.whitelist.put(std::move(a));
}

// ---------------------------------------------------------------------------- /ban, /ban-ip, /banlist, /pardon, /pardon-ip

// banPlayers
i32 Game::Gate::ban(Invocation& in, const std::string* reason) {
    Game& g = in.game;
    std::vector<Profile> players;
    if (!profiles(in, players)) return 0;
    i32 count = 0;
    for (const Profile& player : players) {
        if (g.access_.banned(player.uuid, wall_ms())) continue;
        Ban ban = new_ban(g.text_name(in.source), player.uuid, player.name, reason);
        const Text why = reason_message(ban);
        put(g, Setting::kBanned, std::move(ban));
        ++count;
        in.success(tr("commands.ban.success").arg(Text::literal(player.name)).arg(why));
        put_out(g, player.uuid, "multiplayer.disconnect.banned");
    }
    if (count == 0) return in.fail(tr("commands.ban.failed"));
    return count;
}

// banIpOrName, banIp
i32 Game::Gate::ban_ip(Invocation& in, const std::string* reason) {
    Game& g = in.game;
    const std::string target(in.string("target"));
    std::string ip = target;
    Address address{};
    const std::vector<Online> all = online(g);
    if (!parse_address(target, address)) {
        const auto player = std::find_if(all.begin(), all.end(), [&](const Online& p) { return same_name(p.name, target); });
        if (player == all.end() || player->address == Address{}) return in.fail(tr("commands.banip.invalid"));
        address = player->address;
        ip = address_text(address);
    }
    if (g.access_.banned_address(address, wall_ms())) return in.fail(tr("commands.banip.failed"));
    std::vector<const Online*> players;  // getPlayersWithAddress
    for (const Online& p : all)
        if (p.address == address) players.push_back(&p);
    Ban ban = new_ban(g.text_name(in.source), address, ip, reason);
    const Text why = reason_message(ban);
    put(g, Setting::kBannedIp, std::move(ban));
    in.success(tr("commands.banip.success").arg(ip).arg(why));
    if (!players.empty()) {
        Text names;  // EntitySelector.joinNames
        for (usize i = 0; i < players.size(); ++i) {
            Text name = g.player_display_name(players[i]->name, players[i]->uuid);
            if (players.size() == 1) {
                names = std::move(name);
                break;
            }
            if (i) names.append(Text::literal(", ").color(Color::kGray));
            names.append(std::move(name));
        }
        in.success(tr("commands.banip.info").arg(static_cast<i32>(players.size())).arg(std::move(names)));
    }
    for (const Online* p : players) put_out(g, p->uuid, "multiplayer.disconnect.ip_banned");
    return static_cast<i32>(players.size());
}

// showList: of players, of addresses, or of the one behind the other.
i32 Game::Gate::banlist(Invocation& in) {
    const Access& access = in.game.access_;
    const i64 now = wall_ms();
    std::vector<const Ban*> list;
    const auto add = [&](const UserList<Ban>& bans) {
        for (const Ban* ban : bans.all())
            if (!ban->over(now)) list.push_back(ban);
    };
    if (!in.has("ips")) add(access.bans);
    if (!in.has("players")) add(access.ip_bans);
    if (list.empty()) {
        in.success(tr("commands.banlist.none"), false);
        return 0;
    }
    in.success(tr("commands.banlist.list").arg(static_cast<i32>(list.size())), false);
    for (const Ban* ban : list)
        in.success(tr("commands.banlist.entry").arg(Text::literal(ban->who)).arg(ban->source).arg(reason_message(*ban)), false);
    return static_cast<i32>(list.size());
}

i32 Game::Gate::pardon(Invocation& in) {
    Game& g = in.game;
    std::vector<Profile> players;
    if (!profiles(in, players)) return 0;
    i32 count = 0;
    for (const Profile& player : players) {
        if (!g.access_.banned(player.uuid, wall_ms())) continue;
        take(g, Setting::kBanned, player.uuid);
        ++count;
        in.success(tr("commands.pardon.success").arg(Text::literal(player.name)));
    }
    if (count == 0) return in.fail(tr("commands.pardon.failed"));
    return count;
}

i32 Game::Gate::pardon_ip(Invocation& in) {
    Game& g = in.game;
    const std::string ip(in.string("target"));
    Address address{};
    if (!parse_address(ip, address)) return in.fail(tr("commands.pardonip.invalid"));
    if (!g.access_.banned_address(address, wall_ms())) return in.fail(tr("commands.pardonip.failed"));
    take(g, Setting::kBannedIp, address);
    in.success(tr("commands.pardonip.success").arg(ip));
    return 1;
}

// ---------------------------------------------------------------------------- /whitelist

i32 Game::Gate::whitelist_on(Invocation& in) {
    Game& g = in.game;
    if (g.access_.use_whitelist) return in.fail(tr("commands.whitelist.alreadyOn"));
    g.access_.use_whitelist = true;
    g.tell_hub(Setting::kUseWhitelist, 1);
    in.success(tr("commands.whitelist.enabled"));
    put_out_unlisted(g);
    return 1;
}

i32 Game::Gate::whitelist_off(Invocation& in) {
    Game& g = in.game;
    if (!g.access_.use_whitelist) return in.fail(tr("commands.whitelist.alreadyOff"));
    g.access_.use_whitelist = false;
    g.tell_hub(Setting::kUseWhitelist, 0);
    in.success(tr("commands.whitelist.disabled"));
    return 1;
}

i32 Game::Gate::whitelist_list(Invocation& in) {
    const std::vector<const Allowed*> list = in.game.access_.whitelist.all();
    if (list.empty()) {
        in.success(tr("commands.whitelist.none"), false);
        return 0;
    }
    std::string names;
    for (const Allowed* a : list) {
        if (!names.empty()) names += ',';
        names += a->who;
    }
    in.success(tr("commands.whitelist.list").arg(static_cast<i32>(list.size())).arg(names), false);
    return static_cast<i32>(list.size());
}

i32 Game::Gate::whitelist_add(Invocation& in) {
    Game& g = in.game;
    std::vector<Profile> targets;
    if (!profiles(in, targets)) return 0;
    i32 count = 0;
    for (const Profile& target : targets) {
        if (g.access_.whitelist.find(target.uuid)) continue;
        g.access_.whitelist.put({target.uuid, target.name});
        g.tell_hub(Setting::kWhitelisted, allowed_word(true, target.name), target.uuid);
        in.success(tr("commands.whitelist.add.success").arg(Text::literal(target.name)));
        ++count;
    }
    if (count == 0) return in.fail(tr("commands.whitelist.add.failed"));
    return count;
}

i32 Game::Gate::whitelist_remove(Invocation& in) {
    Game& g = in.game;
    std::vector<Profile> targets;
    if (!profiles(in, targets)) return 0;
    i32 count = 0;
    for (const Profile& target : targets) {
        if (!g.access_.whitelist.take(target.uuid)) continue;
        g.tell_hub(Setting::kWhitelisted, allowed_word(false, {}), target.uuid);
        in.success(tr("commands.whitelist.remove.success").arg(Text::literal(target.name)));
        ++count;
    }
    if (count == 0) return in.fail(tr("commands.whitelist.remove.failed"));
    put_out_unlisted(g);
    return count;
}

// The file is the hub's to read: it is said at once, as in vanilla - whatever comes of it, vanilla too leaves to the log -, and
// what is on it holds a loop or two later. Who is not on it is put out by the hub then (Hub::whitelist_read).
i32 Game::Gate::whitelist_reload(Invocation& in) {
    in.game.whitelist_is_old_ = true;
    in.game.tell_hub(Setting::kReloadWhitelist, 1);
    in.success(tr("commands.whitelist.reloaded"));
    return 1;
}

// ---------------------------------------------------------------------------- /op, /deop

i32 Game::Gate::op(Invocation& in) {
    std::vector<Profile> players;
    if (!profiles(in, players)) return 0;
    i32 count = 0;
    for (const Profile& player : players) {
        if (!in.game.set_op(player.uuid, player.name, true)) continue;
        ++count;
        in.success(tr("commands.op.success").arg(player.name));
    }
    if (count == 0) return in.fail(tr("commands.op.failed"));
    return count;
}

i32 Game::Gate::deop(Invocation& in) {
    std::vector<Profile> players;
    if (!profiles(in, players)) return 0;
    i32 count = 0;
    for (const Profile& player : players) {
        if (!in.game.set_op(player.uuid, player.name, false)) continue;
        ++count;
        in.success(tr("commands.deop.success").arg(player.name));
    }
    if (count == 0) return in.fail(tr("commands.deop.failed"));
    put_out_unlisted(in.game);
    return count;
}

// ---------------------------------------------------------------------------- suggestions

void Game::Gate::suggest(Game& g, std::string_view list, std::vector<std::string>& out) {
    const i64 now = wall_ms();
    if (list == "operators") {  // getOpNames
        for (const Op& op : g.ops_) out.push_back(op.name);
    } else if (list == "banned" || list == "banned_addresses") {  // getUserList
        for (const Ban* ban : (list == "banned" ? g.access_.bans : g.access_.ip_bans).all())
            if (!ban->over(now)) out.push_back(ban->who);
    } else if (list == "whitelisted") {  // getWhiteListNames
        for (const Allowed* a : g.access_.whitelist.all()) out.push_back(a->who);
    } else {  // "not_whitelisted", "no_operators": who is online and on neither
        const bool ops = list == "no_operators";
        for (Online& p : online(g))
            if (ops ? g.find_op(p.uuid) == kNone : !g.access_.whitelist.find(p.uuid)) out.push_back(std::move(p.name));
    }
}

}  // namespace server
