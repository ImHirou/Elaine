// SPDX-License-Identifier: GPL-3.0-or-later
// Server settings: server.properties-compatible keys plus a few of our own, overridable on the
// command line as --key=value (e.g. --server-port=25570 --online-mode=false). What this server can leave out or do
// otherwise than vanilla is a file of its own, and stands in `options` (server/options.hpp).
#pragma once

#include <string>

#include "base/types.hpp"
#include "server/game_mode.hpp"
#include "server/options.hpp"

namespace server {

struct Settings {
    std::string bind_ip = "0.0.0.0";  // server-ip
    u16 port = 25565;                 // server-port
    std::string motd = "A Minecraft Server";
    std::string status_contact_details;  // status-contact-details: whom to ask about this server; in its status, unless empty
    // allowed-connection-ids: who names none of these in its handshake is not let in (server/login/intent.hpp). Empty: everybody
    std::string allowed_connection_ids;
    u32 max_players = 500;  // max-players
    // No setting: how many operators there are who may come into a full server (bypassesPlayerLimit, which only ops.json says),
    // and so how many seats there are beside those. Set once, before anybody reads the settings (src/main.cpp).
    u32 spare_seats = 0;
    u32 seats() const { return max_players + spare_seats; }
    bool online_mode = true;           // online-mode
    i32 key_rotation_period = 60;      // key-rotation-period-seconds: how long logins are shown one key (crypto::ServerKeyPair)
    i32 compression_threshold = 256;   // network-compression-threshold (-1 = off)
    u32 view_distance = 10;            // view-distance
    u32 simulation_distance = 10;      // simulation-distance
    u32 entity_broadcast_range = 100;  // entity-broadcast-range-percentage: scales how far entities are shown
    u32 net_threads = 0;               // net-threads: io_uring reactors; 0: as many as net_threads_for() says
    u32 login_timeout = 30;            // login-timeout: seconds a connection may take to become a player
    std::string session_server = "https://sessionserver.mojang.com";  // session-server
    std::string brand = "vanilla";                                    // server-brand: shown on the client's F3 screen
    bool debug = false;                                               // debug: verbose logging
    u32 op_permission_level = 4;                                      // op-permission-level: what /op gives
    u32 command_spam_threshold = 10;  // command-spam-threshold-seconds: commands in a row that get a player thrown out
    // player-idle-timeout: minutes a player may do nothing before it is thrown out; 0 or less: for ever (vanilla's
    // default). `/setidletimeout` changes it until the server stops (this server does not write server.properties).
    i32 player_idle_timeout = 0;
    // pause-when-empty-seconds: with nobody on for so long the world is saved and nothing ticks until somebody comes
    // (Hub::watch_empty); 0 or less: never. (Vanilla's default.)
    i32 pause_when_empty_seconds = 60;
    u32 chat_spam_threshold = 10;  // chat-spam-threshold-seconds: ...and chat messages
    // Is who comes in who it says it is - because this server has asked Mojang, or the proxy in front of it has? Then a name is
    // Mojang's to know (server/names.hpp), and `login` says "onlineMode": without that word a client shows no faces in its list
    // of players (PlayerTabOverlay) and sends no key for its chat (ClientPacketListener.handleLogin).
    bool authenticates() const { return online_mode || (options.proxy.mode != 0 && options.proxy.online_mode); }
    // enforce-secure-profile: who has no key that Mojang signed says nothing. Only where Mojang's own are here to check
    // that by (DedicatedServer.enforceSecureProfile; docs/conventions/chat.md), so never in offline mode. Vanilla's default.
    bool enforce_secure_profile = true;
    // services-server: who is asked for them, in online mode. (Where Mojang's directory of services has it:
    // discovery.minecraftservices.com, authentication/getPublicKeys.)
    std::string services_server = "https://api.minecraftservices.com";
    // ops-file: the operators (vanilla's ops.json). Where it lies the other lists of who may come in do (server/access.hpp).
    std::string ops_file = "ops.json";
    // white-list: only who is on the whitelist, or an operator, may come in. `/whitelist on` and `off` stand over it until it is
    // changed here (access.json). Vanilla 26.3's default is true: this server lets in whom it always did until it
    // is told otherwise, and says at its start which it is.
    bool white_list = false;
    bool enforce_whitelist = false;  // enforce-whitelist: ...and who is not on it is put out as it is switched on or changed
    // profile-server: who is asked whose a name is that a command names and this server has not seen (server/names.hpp), in
    // online mode. (Where Mojang's directory of services has it: discovery.minecraftservices.com, profiles/getByName.)
    std::string profile_server = "https://api.mojang.com";
    // level-name: the world's directory (server/save/world_info.hpp). Empty: the world is not kept -
    // nothing is written and no chunk leaves memory.
    std::string level_name = "world";
    // level-seed: the seed of a world that is made new (WorldOptions.parseSeed: a number is
    // itself, any other text its String.hashCode(), nothing a random one). A world that is
    // there keeps the seed it was made with.
    std::string level_seed;
    // level-type: what generates a world that is made new - a world preset, the jar's or a data pack's:
    // `minecraft:flat`, `minecraft:amplified`... or `minecraft:normal` (the overworld's terrain with everything its
    // biomes put into it: src/worldgen), which is the default, as it is vanilla's.
    std::string level_type = "minecraft:normal";
    // ...in full, "minecraft:flat" of `flat` and of `:flat` (Identifier.tryParse); "": it is no identifier.
    std::string preset() const;
    // generator-settings: of a flat one what it is of (FlatLevelGeneratorSettings' JSON: `{"layers": [...], "biome": ...}`); of
    // any other nothing.
    std::string generator_settings;
    // generate-structures: whether a world of terrain that is made new has structures - the ones
    // this server makes (WorldOptions.generateStructures; vanilla's default). A world that is
    // there keeps the structures it was made with (world.json), whatever this says.
    bool generate_structures = true;
    // generate-nether-and-end: whether the nether and the end of a world that is made new have their terrain - what
    // vanilla makes there whatever level-type says, and the default. Without it they are the void, as they were
    // before this server made them (and as the tests want them: a place with nothing in it). A world that is there
    // keeps what it was made with (world.json).
    bool generate_nether_and_end = true;
    bool sync_chunk_writes = true;  // sync-chunk-writes: fdatasync around every write of a region (world/region.hpp)
    // worker-threads: threads that read, write and generate chunks. One of them is kept for what is short (base/workers.hpp),
    // so of two one generates; a single one does everything. 0: as many as there are processors for the server, two at
    // least and sixteen at most (base::usable_processors).
    u32 worker_threads = 0;
    u32 chunk_unload_seconds = 10;  // chunk-unload-seconds: how long a chunk stays loaded once nobody is near
    // generation-cache-mb: how much of what the generator made beyond what was asked for - chunks
    // nobody is near yet, the halves of areas further out - is kept for the next chunk beside it.
    // What the workers are at is not in it: up to twice as many areas of sixteen chunks as there are
    // workers that generate. (The default was chosen without a measurement.) Each dimension keeps as much; where a data pack has
    // brought more than three that are generated, three times that is what all of them have.
    u32 generation_cache_mb = 256;
    u32 autosave_seconds = 300;  // autosave-seconds: how long a chunk that changed may wait to be written
    // max-chained-neighbor-updates: how many neighbour updates one block change may set off
    // before the rest are skipped (CollectingNeighborUpdater); negative: any number.
    i32 max_chained_neighbor_updates = 1000000;
    // What follows is a game rule each, until /gamerule says otherwise: that is the world's to keep (server/game_rules.hpp).
    u32 random_tick_speed = 3;  // random-tick-speed: the game rule random_tick_speed
    bool advance_time = true;   // advance-time: the game rule advance_time - do the world's clocks run?
    // advance-weather: the game rule advance_weather - does the weather go through its cycle (and
    // clear when a night is slept through)? What /weather sets stands for good without it.
    bool advance_weather = true;
    // spawn-mobs, spawn-monsters: the game rules spawn_mobs - do mobs spawn by themselves, in a chunk that
    // ticks and in one that is new - and spawn_monsters: of them, those that are no friends.
    bool spawn_mobs = true, spawn_monsters = true;
    // water-source-conversion: the game rule of that name - does water between two sources of
    // it, over solid ground or a third, become a source itself (FlowingFluid.getNewLiquid)?
    bool water_source_conversion = true;
    bool lava_source_conversion = false;  // lava-source-conversion: the same of lava
    // respawn-radius: the game rule respawn_radius - how far about the world's spawn, in blocks, a newcomer and who has no
    // place of its own to come back to may appear.
    i32 respawn_radius = 10;
    // tick-rate: ticks a second, what vanilla's /tick rate sets (1 to 10000) - until there is a /tick.
    // What is counted in seconds (keep-alives, autosaves, chunk-unload-seconds) stays in seconds.
    float tick_rate = 20.0f;
    // gamemode: what a player who was not here before is (a name or GameType's id, as
    // DedicatedServerProperties reads it; `/defaultgamemode` changes it). Vanilla's default is
    // survival: creative here until there is a survival to play.
    GameType gamemode = GameType::kCreative;
    // difficulty: a name or an id, as DedicatedServerProperties reads it (`/difficulty` changes it;
    // a server's properties are its world's difficulty with every start, as in vanilla). The default is vanilla's.
    Difficulty difficulty = Difficulty::kEasy;
    // natural-health-regeneration: the game rule of that name - does a player that has eaten heal
    // by itself (FoodData.tick), and one in a peaceful world at any rate?
    bool natural_health_regeneration = true;
    // players-sleeping-percentage: the game rule of that name - of a hundred players who are no
    // spectators, how many must sleep for the night to pass; over a hundred, none does (`/gamerule`).
    i32 players_sleeping_percentage = 100;
    // pvp: the game rule of that name - may a player hurt a player (ServerPlayer.canHarmPlayer).
    bool pvp = true;
    bool force_gamemode = false;  // force-gamemode: and what everyone who joins is, whatever it was
    // allow-flight: may who is no creative player hang in the air, itself or on what it steers, for as long as it likes? Else its
    // client is put out after eighty ticks of it (Game::tick_aloft). The default is vanilla's.
    bool allow_flight = false;
    // The remote console (server/remote_console.hpp): enable-rcon, rcon.port, rcon.password. A port or a password that cannot be
    // is no mistake that keeps the server from starting: it is said, and there is no remote console (RconThread.create).
    bool enable_rcon = false;
    i32 rcon_port = 25575;
    std::string rcon_password;
    // broadcast-rcon-to-ops, broadcast-console-to-ops: whether the operators read what a line that came by RCON, or was typed on
    // the console, has done.
    bool broadcast_rcon_to_ops = true, broadcast_console_to_ops = true;
    // The server list's old question (UDP): enable-query, query.port.
    bool enable_query = false;
    i32 query_port = 25565;
    // The data packs (docs/conventions/data-packs.md). function-permission-level: what the lines of a function may do, whoever
    // runs it (packs::Functions::level); what runs by itself - `load`, `tick`, what was put off - is a gamemaster's all the same.
    // initial-enabled-packs, initial-disabled-packs: which are on and which are not in a world that is
    // made new, by their ids and with commas between them; one that is in neither is switched on. `--safeMode`: none is but the
    // program's own.
    u32 function_permission_level = 2;
    std::string initial_enabled_packs = "vanilla", initial_disabled_packs;
    bool safe_mode = false;

    Options options;

    // tick-on-ping: for the tests (tests/integration/run.py), and for nobody else - whoever plays could make the time go as fast
    // as they like. The next tick begins when a player's ping asks for it (Mail::ask_tick) and nothing is under way any more,
    // instead of when it is due: a test that lets twenty ticks pass sends twenty pings, and waited a fifth of a second for them
    // in which nobody had anything to do. Every game's loops begin together then, as those of a frozen server do (Hub::conduct).
    bool tick_on_ping = false;
};

// How many reactors a server has whose settings do not say, on a machine with so many processors for it.
//   What they read, frame and hand to the system one does for a thousand players. What asks for more is the cipher, which takes
// 3 ms a megabyte: two and a half megabytes are what a tick tells five hundred who all see each other (docs/architecture.md,
// "What a tick of this costs") - 8 ms, if the processor is nobody else's, until the last of them has it. So where connections are
// enciphered there is a reactor for every 250 seats begun: such a crowd has its tick within 4 ms, and one of 250, whose bytes are
// a quarter of that, within 2. And no more than a quarter of the processors: the games, the workers and the system have the rest,
// and two of a core share the one unit that does this. A server that enciphers nothing has one, and so has every small one.
//   One more costs up to 31 MiB, which the system gives as it is first used: 8 for each game's inbound ring - four times the
// largest packet, whoever's it is, so it is no smaller for a reactor that has fewer connections -, 4 of receive buffers, 3 for
// the rest.
inline constexpr u32 kMostNetThreads = 64;
u32 net_threads_for(const Settings& s, u32 processors);

// Missing file is not an error (defaults apply). Returns false + err on a malformed value.
bool load_properties(const std::string& path, Settings& s, std::string& err);
// The files, then the flags, which stand over them. The options' lie beside server.properties, or where --options says.
bool apply_args(int argc, char** argv, Settings& s, std::string& config_path, std::string& err);

}  // namespace server
