// SPDX-License-Identifier: GPL-3.0-or-later
// What this server can leave out, or do otherwise than vanilla: a file of its own beside server.properties,
// named after the program (kOptionsFile), and on the command line as --group.name=value.
//
// What vanilla has a place for is not here (docs/conventions/options.md): a game rule is a game rule
// (server/game_rules.hpp), a key of server.properties stays one (server/settings.hpp).
//
// An option is a field of Options and a row of kOptions, which is all that reading the file, writing a new
// one and the command line go by. It is entered together with what it does, and what is switched off costs
// nothing: no thread, no table, no work on a tick but the test of a flag.
//
// Set before anything of the server is made, and never changed while it runs: whoever has the Settings reads
// `s_.options` from any thread.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace server {

struct Options {
    // Of the three dimensions, those a server may do without: no game, no thread, no table - and no way there.
    struct {
        bool nether = true, end = true;
    } dimensions;
    struct {
        // What is kept of what a player did (docs/conventions/records.md).
        bool statistics = true, advancements = true, recipe_book = true;
        bool hunger = true;         // whether anybody gets hungry (docs/conventions/hunger.md)
        bool join_messages = true;  // "Steve joined the game", "Steve left the game"
    } players;
    // What comes to the disk. Without `world` the world is read and nothing of it is written, nor is it held against another
    // server that does the same; without `players` nobody's file is read or written, and whoever comes is new.
    struct {
        bool world = true, players = true;
    } saving;
    struct {
        bool think = true;     // whether mobs are asked what they want (docs/conventions/mob-ai.md, "Who dozes")
        i32 awake_within = 0;  // ...of how many blocks from a player; 0: everywhere
        i32 spawn_every = 1;   // ticks from one round of natural spawning to the next (docs/conventions/spawning.md)
        // MobCategory.getMaxInstancesPerChunk: how many of a category there are to 289 chunks, and to a player.
        struct {
            i32 monster = 70, creature = 10, ambient = 15, axolotls = 5, underground_water_creature = 5, water_creature = 5,
                water_ambient = 20;
        } caps;
    } mobs;
    struct {
        i32 item_seconds = 300, arrow_seconds = 60, orb_seconds = 300;  // how long what lies about lies there
        bool push = true;                                               // whether what lives pushes what lives
    } entities;
    struct {
        bool fluids = true;      // whether water and lava flow (docs/conventions/fluids.md)
        bool vibrations = true;  // whether anybody hears a game event (docs/conventions/game-events.md)
    } world;
    struct {
        i32 compression_level = 4;  // libdeflate's, of whatever goes out deflated (proto/frame.hpp)
    } network;
    // Who stands in front of this server and says for whom it speaks (docs/conventions/proxies.md): read by open_proxy
    // (server/login/forwarding.hpp), which makes a server::Proxy of it.
    struct {
        u8 mode = 0;              // a ProxyMode
        bool online_mode = true;  // whether the proxy asks Mojang who somebody is: Settings::authenticates
        std::string secret, secret_file;
        std::vector<std::string> tokens;
        std::vector<std::string> trusted = {"127.0.0.0/8", "::1"};
        bool haproxy = false;
    } proxy;
};

// A row for each option, in the order they are written in: those of one group (what stands before the dot)
// one after another. What it may be follows from the field it has.
struct OptionRow {
    enum Type : u8 { kFlag, kWhole, kReal, kText, kTexts, kChoice };

    std::string_view path;  // "dimensions.nether"
    Type type;
    union {
        bool& (*flag)(Options&);
        i32& (*whole)(Options&);                       // from `least` to `most`
        double& (*real)(Options&);                     // likewise
        std::string& (*text)(Options&);                // any text
        std::vector<std::string>& (*texts)(Options&);  // a list of them
        u8& (*choice)(Options&);                       // the place of its word among `choices`
    };
    double least = 0, most = 0;
    std::string_view choices = {};  // "none|velocity|bungeecord"

    constexpr OptionRow(std::string_view at, bool& (*field)(Options&)) : path(at), type(kFlag), flag(field) {}
    constexpr OptionRow(std::string_view at, i32& (*field)(Options&), i32 from, i32 to)
        : path(at), type(kWhole), whole(field), least(from), most(to) {}
    constexpr OptionRow(std::string_view at, double& (*field)(Options&), double from, double to)
        : path(at), type(kReal), real(field), least(from), most(to) {}
    constexpr OptionRow(std::string_view at, std::string& (*field)(Options&)) : path(at), type(kText), text(field) {}
    constexpr OptionRow(std::string_view at, std::vector<std::string>& (*field)(Options&))
        : path(at), type(kTexts), texts(field) {}
    constexpr OptionRow(std::string_view at, u8& (*field)(Options&), std::string_view words)
        : path(at), type(kChoice), choice(field), choices(words) {}
};
extern const std::string_view kOptionsFile;  // the program's name and ".json"

std::span<const OptionRow> option_rows();  // all there are (server/options.cpp)

// The options a file has the word of: comments and a comma behind the last are taken, as people leave them. A path there is no
// option of is no mistake - the file may be of a version that has it, or misspelled - and is named in `unknown`.
// False, with `err`, for what is no JSON or no value of its option: a server that is told something wrong does not start.
bool read_options(std::string_view json, Options& out, std::vector<std::string>& unknown, std::string& err);
// One of them by its path, as the command line says it; a list's texts with commas between them.
bool set_option(Options& out, std::string_view path, std::string_view value, std::string& err);
// The file as it is written where there is none: every option, at what `o` has.
std::string options_json(const Options& o);
// The file at `path`: read; or, where there is none and one can be made, written, so that whoever looks finds what there is to
// set. False, with `err`, as read_options.
bool load_options(const std::string& path, Options& out, std::string& err);

}  // namespace server
