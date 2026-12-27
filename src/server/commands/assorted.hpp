// SPDX-License-Identifier: GPL-3.0-or-later
// Six commands that share nothing but their size: `/tag`, `/enchant`, `/random`, `/spreadplayers`, `/fetchprofile`,
// `/stopwatch` - a file each beside this one, called by the lines of the same names in Game::Commands. And what the last two
// kinds of line wait for that do not end where they are run: a spread for its chunks, a profile for Mojang.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "server/commands/command.hpp"
#include "server/game.hpp"

namespace server {

struct Game::Assorted {
    // What was done to how many, for Commands::feedback: of one by its name, of more by their number (Text::kHole). Where nobody
    // hears of it (Invocation::heard) there are no words, not even empty ones: three texts are three hundred bytes each, and to
    // make them and let go of them was a seventh of what `tag @s add x` takes in a pack.
    struct Tally {
        struct Words {
            text::Text single, multiple, failed;
        };
        u32 count = 0;
        std::optional<Words> words;
        explicit Tally(const cmd::Invocation& in) {
            if (in.heard()) words.emplace();
        }
    };

    // Whom a selector names, everywhere, where the line only reads them (Game::selectors_of): nobody is a failure.
    static bool whom(cmd::Invocation& in, std::string_view argument, std::vector<cmd::Named>& out);

    // ---- tag.cpp. Entity.addTag, removeTag: false, it has as many as it may, has it already - or has it not.
    static bool add_tag(Game& g, u32 row, const std::string& tag);
    static bool remove_tag(Game& g, u32 row, std::string_view tag);
    static bool change_tags(cmd::Invocation& in, const std::vector<u32>& slots, Tally& out);
    static i32 list_tags(cmd::Invocation& in);

    // ---- enchant.cpp. `given`: how many the line named, in every dimension. False: the source has been told why not.
    static bool enchant(cmd::Invocation& in, const std::vector<u32>& slots, u32 given, Tally& out);

    // ---- random.cpp. `by`: the source's display name.
    static i32 random(cmd::Invocation& in, const text::Text& by);

    // ---- spreadplayers.cpp
    static i32 spread(cmd::Invocation& in);

    // ---- fetchprofile.cpp. `who`: whom `entity` names.
    static i32 fetch_profile(cmd::Invocation& in);
    static i32 fetch_profile_of(cmd::Invocation& in, const cmd::Named& who);

    // ---- stopwatch.cpp
    static i32 stopwatch(cmd::Invocation& in);

    // ---- assorted.cpp
    // What the lists of these lines offer: `=@random_sequences`, `=@tags`, and a stopwatch.
    static bool suggest(Game& g, u32 player, const cmd::Registry::Asked& asked, std::vector<std::string>& out);

    // What waits, of this game's; made when something does, gone when nothing does (Game::assorted_).
    struct Scatter;
    struct Question {
        u64 number = 0;  // Profiles::ask
        cmd::Source source;
        std::string_view key;  // "commands.fetchprofile.name", ".id": what is said of it
        std::string argument;
        std::string line;  // as it was typed: what is not done when the server stops
    };
    struct Waits {
        std::vector<Question> questions;
        std::vector<std::unique_ptr<Scatter>> spreads;
        usize next = 0;                  // whose turn it is
        u64 tick = ~0ull, spent_ns = 0;  // what the spreads of this tick have taken of it
        bool may_spread(const Game& g);
        Waits();
        ~Waits();  // (spreadplayers.cpp, which knows what a Scatter is)
    };
    static Waits& waits(Game& g);
    // Once a loop while there is any, where the console's lines are run.
    static void tend(Game& g);
    static void tend_spreads(Game& g, Waits& w);
    static void finish_spread(Game& g, Waits& w, usize i, bool done);
    // The server stops: whoever waits is told that it is not done, as of any line that does (Game::not_done).
    static void stop(Game& g);
    static void stop_spreads(Game& g, Waits& w);

    // What Mojang said (null: there is nobody), told to who asked.
    static void answer_question(Game& g, const Question& q, const FullProfile* found);

    // What comes later is told to who typed the line, wherever that is by then (Game::told_in).
    static void answer(Game& g, const cmd::Source& source, const text::Text& text, bool success, bool broadcast);
};

}  // namespace server
