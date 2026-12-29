// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/settings.hpp"

#include <yyjson.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <string_view>

#include "base/platform.hpp"
#include "nbt/snbt.hpp"
#include "proto/identifier.hpp"
#include "proto/wire.hpp"
#include "server/packs/json.hpp"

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

// ---- a file of java.util.Properties
//
// What vanilla has written is not what it reads as: every colon, '=', '#' and '!' of a value has a backslash before it. And what
// somebody wrote by hand may be any of the rest: a line that ends with a backslash goes on in the next, a key ends at the first
// '=', ':' or blank that has none before it, "\u00e9" is a letter.

constexpr bool blank(char c) { return c == ' ' || c == '\t' || c == '\f'; }

// Properties.LineReader.readLine: the next line that is no comment and not empty, with those that it goes on in, of however many
// letters. False: there is none.
bool next_line(std::string_view& left, std::string& line) {
    line.clear();
    bool blanks = true, goes_on = false, backslash = false;  // skipWhiteSpace, appendedLineBegin, precedingBackslash
    while (!left.empty()) {
        const char c = left.front();
        left.remove_prefix(1);
        const bool ends = c == '\n' || c == '\r';
        if (blanks) {
            if (blank(c) || (ends && !goes_on)) continue;
            blanks = goes_on = false;
        }
        if (line.empty() && (c == '#' || c == '!')) {
            left.remove_prefix(std::min(left.find_first_of("\r\n"), left.size()));
            blanks = true;
        } else if (!ends) {
            line += c;
            backslash = c == '\\' && !backslash;
        } else if (line.empty()) {
            blanks = true;
        } else if (!backslash) {
            return true;
        } else {
            line.pop_back();
            blanks = goes_on = true, backslash = false;
            if (c == '\r' && left.starts_with('\n')) left.remove_prefix(1);
        }
    }
    if (backslash) line.pop_back();
    return !line.empty();
}

// Properties.loadConvert. False: it is no such file ("Malformed \uxxxx encoding.").
bool without_backslashes(std::string_view v, std::string& out) {
    std::string mutf8;
    for (usize i = 0; i < v.size(); ++i) {
        if (v[i] != '\\') {
            mutf8 += v[i];
            continue;
        }
        if (++i == v.size()) break;  // (none is the last: next_line)
        if (v[i] == 'u') {
            u32 unit = 0;
            const char* const digits = v.data() + i + 1;
            if (v.size() - i < 5 || std::from_chars(digits, digits + 4, unit, 16).ptr != digits + 4) return false;
            i += 4;
            if (unit != 0 && unit < 0x80) {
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
    out = nbt::to_utf8(mutf8);  // (a letter beyond the BMP is written as its two halves)
    return true;
}

// Properties.load0, of one line.
bool key_and_value(std::string_view line, std::string& key, std::string& value) {
    usize end = 0;
    for (bool backslash = false; end < line.size(); ++end) {
        const char c = line[end];
        if (!backslash && (c == '=' || c == ':' || blank(c))) break;
        backslash = c == '\\' && !backslash;
    }
    usize from = end;
    for (bool separated = false; from < line.size(); ++from) {
        if (blank(line[from])) continue;
        if (separated || (line[from] != '=' && line[from] != ':')) break;
        separated = true;
    }
    return without_backslashes(line.substr(0, end), key) && without_backslashes(line.substr(from), value);
}

// Settings.loadFromFile: a file that is no UTF-8 is ISO 8859-1.
std::string as_utf8(std::string bytes) {
    if (proto::utf16_units(bytes) >= 0) return bytes;
    std::string out;
    out.reserve(bytes.size() + bytes.size() / 8);
    for (const char c : bytes) {
        const u8 b = static_cast<u8>(c);
        if (b >= 0x80) out += static_cast<char>(0xC0 | b >> 6);
        out += static_cast<char>(b >= 0x80 ? 0x80 | (b & 0x3F) : b);
    }
    return out;
}

bool set_key(Settings& s, std::string_view k, std::string_view v, std::string& err) {
    bool ok = true;
    if (k == "server-ip")
        s.bind_ip = v.empty() ? "0.0.0.0" : std::string(v);
    else if (k == "server-port")
        ok = parse_num(v, s.port, 1, 65535);
    else if (k == "motd")
        s.motd = std::string(v);
    else if (k == "status-contact-details")
        s.status_contact_details = std::string(v);
    else if (k == "allowed-connection-ids")
        s.allowed_connection_ids = std::string(v);
    else if (k == "max-players")
        ok = parse_num(v, s.max_players, 1, 100000);
    else if (k == "online-mode")
        ok = parse_bool(v, s.online_mode);
    else if (k == "key-rotation-period-seconds")
        ok = parse_num(v, s.key_rotation_period, INT32_MIN, INT32_MAX);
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
        // DedicatedServerProperties: lower case. (And without a backslash, for whoever types here what stands in the file.)
        s.level_type.clear();
        for (const char c : v)
            if (c != '\\') s.level_type.push_back(static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c));
    } else if (k == "generator-settings") {
        // "GsonHelper.parse(!s.isEmpty() ? s : "{}")": of what is no JSON object vanilla does not start, whatever its world is
        // of; and what stands behind one it does not look at.
        packs::Json json;
        std::string why;
        s.generator_settings.clear();
        if (!v.empty() && (!json.parse(v, why, true) || !yyjson_is_obj(json.root()))) {
            err = "generator-settings is no JSON object" + (why.empty() ? std::string() : " (" + why + ")") + ": '" +
                  std::string(v.substr(0, 200)) + "'";
            return false;
        }
        if (usize length = 0; yyjson_obj_size(json.root()) != 0) {
            char* const text = yyjson_val_write(json.root(), 0, &length);
            if (text) s.generator_settings.assign(text, length);
            std::free(text);
        }
    } else if (k == "generate-structures")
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

std::string Settings::preset() const {
    proto::Identifier id;
    return proto::parse_identifier(level_type, id) ? std::string(id.ns) + ":" + std::string(id.path) : std::string();
}

bool load_properties(const std::string& path, Settings& s, std::string& err) {
    // (One that is there and cannot be read is no reason to go on as if nobody had said anything.)
    constexpr i64 kMost = 64 << 20;
    const base::File f = base::open_file(path.c_str(), base::kOpenRead);
    if (f < 0) {
        if (base::file_missing()) return true;
        err = path + " cannot be read: " + base::file_error();
        return false;
    }
    const i64 size = base::file_size(f);
    std::string bytes(static_cast<usize>(std::clamp<i64>(size, 0, kMost)), '\0');
    const bool read = size >= 0 && size <= kMost && base::pread_all(f, reinterpret_cast<u8*>(bytes.data()), bytes.size(), 0);
    if (!read) err = path + (size > kMost ? " is larger than any such file" : " cannot be read: " + base::file_error());
    base::close_file(f);
    if (!read) return false;
    bytes = as_utf8(std::move(bytes));
    std::string line, key, value;
    for (std::string_view left = bytes; next_line(left, line);) {
        if (!key_and_value(line, key, value)) {
            err = path + ": Malformed \\uxxxx encoding: " + line.substr(0, 200);
            return false;
        }
        // (Java keeps the blanks behind a value. Of the password so does this: it has to be the one that vanilla lets in with.)
        if (!set_key(s, key, key == "rcon.password" ? std::string_view(value) : trim(value), err)) return false;
    }
    return true;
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
