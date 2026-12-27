// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/settings.hpp"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <string_view>

#include "nbt/snbt.hpp"
#include "proto/wire.hpp"

namespace server {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.remove_suffix(1);
    return s;
}

template <class T>
bool parse_num(std::string_view v, T& out, long long lo, long long hi) {
    long long n = 0;
    auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), n);
    if (ec != std::errc() || p != v.data() + v.size() || n < lo || n > hi) return false;
    out = static_cast<T>(n);
    return true;
}

bool parse_float(std::string_view v, float& out, float lo, float hi) {
    float f = 0;
    auto [p, ec] = std::from_chars(v.data(), v.data() + v.size(), f);
    if (ec != std::errc() || p != v.data() + v.size() || !(f >= lo && f <= hi)) return false;
    out = f;
    return true;
}

bool parse_bool(std::string_view v, bool& out) {
    if (v == "true" || v == "1")
        out = true;
    else if (v == "false" || v == "0")
        out = false;
    else
        return false;
    return true;
}

// java.util.Properties.load, of a value as the file has it: "\:" is a colon - which is how a file that vanilla has written has
// every colon, '=', '#' and '!' in it -, "\u00e9" a letter. (Of the password alone: it has to be the one vanilla lets in with.)
// It may have blanks behind it, and a file that is no UTF-8 is ISO 8859-1 (Settings.loadFromFile): here it is the value that
// says.
std::string password_of(std::string_view line) {
    while (line.ends_with('\n') || line.ends_with('\r')) line.remove_suffix(1);
    line.remove_prefix(line.find('=') + 1);
    line.remove_prefix(std::min(line.find_first_not_of(" \t\f"), line.size()));
    std::string latin;
    if (proto::utf16_units(line) < 0) {
        for (const char c : line) {
            const u8 b = static_cast<u8>(c);
            if (b >= 0x80) latin += static_cast<char>(0xC0 | b >> 6);
            latin += static_cast<char>(b >= 0x80 ? 0x80 | (b & 0x3F) : b);
        }
        line = latin;
    }
    const std::string_view v = line;
    std::string mutf8;
    for (usize i = 0; i < v.size(); ++i) {
        if (v[i] != '\\') {
            mutf8 += v[i];
            continue;
        }
        if (++i == v.size()) break;  // (a line that goes on in the next: not read)
        u32 unit = 0;
        if (v[i] == 'u' && v.size() - i > 4 &&
            std::from_chars(v.data() + i + 1, v.data() + i + 5, unit, 16).ptr == v.data() + i + 5) {
            i += 4;
            if (unit < 0x80) {
                mutf8 += static_cast<char>(unit);
            } else if (unit < 0x800) {
                mutf8 += static_cast<char>(0xC0 | unit >> 6);
                mutf8 += static_cast<char>(0x80 | (unit & 0x3F));
            } else {
                mutf8 += static_cast<char>(0xE0 | unit >> 12);
                mutf8 += static_cast<char>(0x80 | (unit >> 6 & 0x3F));
                mutf8 += static_cast<char>(0x80 | (unit & 0x3F));
            }
            continue;
        }
        switch (v[i]) {
            case 't': mutf8 += '\t'; break;
            case 'n': mutf8 += '\n'; break;
            case 'r': mutf8 += '\r'; break;
            case 'f': mutf8 += '\f'; break;
            default: mutf8 += v[i]; break;
        }
    }
    return nbt::to_utf8(mutf8);  // (a letter beyond the BMP is written as its two halves)
}

bool set_key(Settings& s, std::string_view k, std::string_view v, std::string& err) {
    bool ok = true;
    if (k == "server-ip")
        s.bind_ip = v.empty() ? "0.0.0.0" : std::string(v);
    else if (k == "server-port")
        ok = parse_num(v, s.port, 1, 65535);
    else if (k == "motd")
        s.motd = std::string(v);
    else if (k == "max-players")
        ok = parse_num(v, s.max_players, 1, 100000);
    else if (k == "online-mode")
        ok = parse_bool(v, s.online_mode);
    else if (k == "network-compression-threshold")
        ok = parse_num(v, s.compression_threshold, -1, 1 << 20);
    else if (k == "view-distance")
        ok = parse_num(v, s.view_distance, 2, 32);
    else if (k == "simulation-distance")
        ok = parse_num(v, s.simulation_distance, 2, 32);
    else if (k == "entity-broadcast-range-percentage") {
        ok = parse_num(v, s.entity_broadcast_range, 0, 1 << 20);
        s.entity_broadcast_range = std::clamp<u32>(s.entity_broadcast_range, 10, 1000);  // as DedicatedServerProperties does
    } else if (k == "net-threads")
        ok = parse_num(v, s.net_threads, 0, kMostNetThreads);
    else if (k == "login-timeout")
        ok = parse_num(v, s.login_timeout, 1, 3600);
    else if (k == "session-server")
        s.session_server = std::string(v);
    else if (k == "server-brand")
        s.brand = std::string(v);
    else if (k == "debug")
        ok = parse_bool(v, s.debug);
    else if (k == "op-permission-level")
        ok = parse_num(v, s.op_permission_level, 0, 4);
    else if (k == "command-spam-threshold-seconds")
        ok = parse_num(v, s.command_spam_threshold, 0, 1000000);
    else if (k == "player-idle-timeout")
        ok = parse_num(v, s.player_idle_timeout, INT32_MIN, INT32_MAX);
    else if (k == "pause-when-empty-seconds")
        ok = parse_num(v, s.pause_when_empty_seconds, INT32_MIN, INT32_MAX);
    else if (k == "chat-spam-threshold-seconds")
        ok = parse_num(v, s.chat_spam_threshold, 0, 1000000);
    else if (k == "enforce-secure-profile")
        ok = parse_bool(v, s.enforce_secure_profile);
    else if (k == "services-server")
        s.services_server = std::string(v);
    else if (k == "ops-file")
        s.ops_file = std::string(v);
    else if (k == "white-list")
        ok = parse_bool(v, s.white_list);
    else if (k == "enforce-whitelist")
        ok = parse_bool(v, s.enforce_whitelist);
    else if (k == "profile-server")
        s.profile_server = std::string(v);
    else if (k == "level-name")
        s.level_name = std::string(v);
    else if (k == "level-seed")
        s.level_seed = std::string(v);
    else if (k == "level-type") {
        // DedicatedServerProperties: lower case; and a server.properties has its colons escaped.
        s.level_type.clear();
        for (const char c : v)
            if (c != '\\') s.level_type.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
    } else if (k == "generator-settings")
        s.generator_settings = v == "{}" ? std::string() : std::string(v);
    else if (k == "generate-structures")
        ok = parse_bool(v, s.generate_structures);
    else if (k == "generate-nether-and-end")
        ok = parse_bool(v, s.generate_nether_and_end);
    else if (k == "sync-chunk-writes")
        ok = parse_bool(v, s.sync_chunk_writes);
    else if (k == "worker-threads")
        ok = parse_num(v, s.worker_threads, 0, 64);
    else if (k == "chunk-unload-seconds")
        ok = parse_num(v, s.chunk_unload_seconds, 1, 86400);
    else if (k == "generation-cache-mb")
        ok = parse_num(v, s.generation_cache_mb, 0, 1 << 20);
    else if (k == "autosave-seconds")
        ok = parse_num(v, s.autosave_seconds, 1, 86400);
    else if (k == "max-chained-neighbor-updates")
        ok = parse_num(v, s.max_chained_neighbor_updates, -(1 << 30), 1 << 30);
    else if (k == "random-tick-speed")
        ok = parse_num(v, s.random_tick_speed, 0, 4096);
    else if (k == "advance-time")
        ok = parse_bool(v, s.advance_time);
    else if (k == "advance-weather")
        ok = parse_bool(v, s.advance_weather);
    else if (k == "spawn-mobs")
        ok = parse_bool(v, s.spawn_mobs);
    else if (k == "spawn-monsters")
        ok = parse_bool(v, s.spawn_monsters);
    else if (k == "water-source-conversion")
        ok = parse_bool(v, s.water_source_conversion);
    else if (k == "lava-source-conversion")
        ok = parse_bool(v, s.lava_source_conversion);
    else if (k == "respawn-radius")
        ok = parse_num(v, s.respawn_radius, 0, INT32_MAX);
    else if (k == "tick-rate")
        ok = parse_float(v, s.tick_rate, 1.0f, 10000.0f);  // (TickCommand: floatArg(1, 10000))
    else if (k == "gamemode") {
        // dispatchNumberOrString(GameType::byId, GameType::byName): an id there is no mode of
        // and a name there is none of are both survival.
        u32 id = 0;
        if (parse_num(v, id, -(1ll << 31), (1ll << 31) - 1))
            s.gamemode = game_type_by_id(id);
        else if (!game_type_by_name(v, s.gamemode))
            s.gamemode = GameType::kSurvival;
    } else if (k == "difficulty") {
        // dispatchNumberOrString(Difficulty::byId, Difficulty::byName): an id wraps (ByIdMap WRAP).
        u32 id = 0;
        if (parse_num(v, id, 0, (1ll << 31) - 1))
            s.difficulty = static_cast<Difficulty>(id % 4);
        else
            ok = difficulty_by_name(v, s.difficulty);
    } else if (k == "natural-health-regeneration") {
        ok = parse_bool(v, s.natural_health_regeneration);
    } else if (k == "players-sleeping-percentage") {
        ok = parse_num(v, s.players_sleeping_percentage, 0, 2147483647ll);
    } else if (k == "pvp") {
        ok = parse_bool(v, s.pvp);
    } else if (k == "force-gamemode")
        ok = parse_bool(v, s.force_gamemode);
    else if (k == "tick-on-ping")
        ok = parse_bool(v, s.tick_on_ping);
    else if (k == "allow-flight")
        ok = parse_bool(v, s.allow_flight);
    else if (k == "function-permission-level") {
        ok = parse_num(v, s.function_permission_level, INT32_MIN, INT32_MAX);  // (PermissionLevel.byId: the nearest there is)
        s.function_permission_level = static_cast<u32>(std::clamp(static_cast<i32>(s.function_permission_level), 0, 4));
    } else if (k == "initial-enabled-packs")
        s.initial_enabled_packs = std::string(v);
    else if (k == "initial-disabled-packs")
        s.initial_disabled_packs = std::string(v);
    else if (k == "enable-rcon")
        ok = parse_bool(v, s.enable_rcon);
    else if (k == "rcon.port")
        ok = parse_num(v, s.rcon_port, INT32_MIN, INT32_MAX);
    else if (k == "rcon.password")
        s.rcon_password = std::string(v);
    else if (k == "broadcast-rcon-to-ops")
        ok = parse_bool(v, s.broadcast_rcon_to_ops);
    else if (k == "broadcast-console-to-ops")
        ok = parse_bool(v, s.broadcast_console_to_ops);
    else if (k == "enable-query")
        ok = parse_bool(v, s.enable_query);
    else if (k == "query.port")
        ok = parse_num(v, s.query_port, INT32_MIN, INT32_MAX);
    else
        return true;  // unknown keys (vanilla has many we do not implement yet) are ignored
    if (!ok) err = "invalid value for " + std::string(k) + ": '" + std::string(v) + "'";  // (of a password none is)
    return ok;
}

}  // namespace

u32 net_threads_for(const Settings& s, u32 processors) {
    if (!s.online_mode) return 1;
    return std::clamp<u32>(std::min((s.seats() + 249) / 250, processors / 4), 1, kMostNetThreads);
}

bool load_properties(const std::string& path, Settings& s, std::string& err) {
    std::FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return true;
    char line[4096];
    bool ok = true;
    while (ok && std::fgets(line, sizeof line, f)) {
        std::string_view l = trim(line);
        if (l.empty() || l.front() == '#' || l.front() == '!') continue;
        const auto eq = l.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string_view key = trim(l.substr(0, eq)), value = trim(l.substr(eq + 1));
        ok = key == "rcon.password" ? set_key(s, key, password_of(line), err) : set_key(s, key, value, err);
    }
    std::fclose(f);
    return ok;
}

bool apply_args(int argc, char** argv, Settings& s, std::string& config_path, std::string& err) {
    // First pass: --config must be known before the file is read; flags then override the file.
    std::string options_path;
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a.starts_with("--config=")) config_path = std::string(a.substr(9));
        if (a.starts_with("--options=")) options_path = std::string(a.substr(10));
    }
    if (!load_properties(config_path, s, err)) return false;
    if (options_path.empty()) {
        const usize slash = config_path.find_last_of("/\\");
        options_path = config_path.substr(0, slash == std::string::npos ? 0 : slash + 1) + std::string(kOptionsFile);
    }
    if (!load_options(options_path, s.options, err)) return false;
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        if (!a.starts_with("--")) {
            err = "unexpected argument: " + std::string(a);
            return false;
        }
        a.remove_prefix(2);
        if (a == "safeMode") {  // (vanilla's own flag, as its log names it)
            s.safe_mode = true;
            continue;
        }
        if (a.starts_with("config=") || a.starts_with("options=")) continue;
        const auto eq = a.find('=');
        if (eq == std::string_view::npos) {
            err = "expected --key=value, got --" + std::string(a);
            return false;
        }
        // (An option's path has a dot in it. So have three keys of vanilla's: those are named in set_key.)
        const std::string_view key = a.substr(0, eq), value = a.substr(eq + 1);
        const bool option = key.find('.') != std::string_view::npos && !key.starts_with("rcon.") && !key.starts_with("query.");
        if (!(option ? set_option(s.options, key, value, err) : set_key(s, key, value, err))) return false;
    }
    return true;
}

}  // namespace server
