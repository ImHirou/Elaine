// SPDX-License-Identifier: GPL-3.0-or-later
// A run as a game has it: what server/commands/run_queue.hpp puts in its order is done here - in the game that began it, and
// wherever a line of it reaches. docs/conventions/command-execution.md, "A run".
//
//   server/commands/run.cpp        who begins one; the command at the end of a line; what a callback writes
//   server/commands/execute.cpp    the stages of `/execute`
//   server/commands/conditions.cpp ...and what `if` and `unless` ask, in front of a line or as all there is to it
//   server/commands/functions.cpp  `/function`: which functions, with what arguments, and what is said of them
//
// A run belongs to one game and is carried out by it, whole. A source in it may be anywhere, and so may be what a stage asks
// about: that is asked where it is (Game::have), of as many sources at once as stand there. What is asked lies on the stack of
// the one that asks, or in its run; the one that is asked reads and writes it there, and keeps nothing.
//
// (So whatever is kept in a run between two questions is touched by the game's own run alone, and never by what this game does
// for another's: that has what it needs on its stack. A game may be asked while its own run waits for an answer.)
#pragma once

#include <algorithm>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "server/commands/data_access.hpp"
#include "server/commands/kept_lines.hpp"
#include "server/commands/run_queue.hpp"
#include "server/game.hpp"

namespace server {

struct SlotHolder;  // server/items/slot_source.hpp

struct Game::Run {
    // What a callback of this server's does (run::Told::kHost).
    struct Write {
        enum Kind : u8 {
            kNothing,
            kCounts,  // what the line came to, and how often: `came`
            kSays,    // FunctionCommand.FULL_CONTEXT_CALLBACKS: what `function` returned, to who called it
            // ---- `execute store`: what the line came to (`result`), or whether it did
            kScores,  // of the objective `words`[0, ends[0]) the score of each whose name is behind that (ends[i - 1], ends[i])
            kBar,     // of the bar of that id
            kData,    // of `target`, at the path of `part`
        };
        Kind kind = kNothing;
        bool result = false;
        bool quiet = false;  // kScores: nobody hears of the line, and the players are told of the score as the loop ends
        u8 game = 0;         // kData: the dimension the target is in
        Outcome* came = nullptr;
        cmd::Source source;
        KeptLines::Body function;
        KeptLines::Line line;  // `part` is one of its
        const KeptLine::Part* part = nullptr;
        std::string words;
        std::vector<u32> ends;
        usize* held = nullptr;  // Run::names_held_, of which `words` is a part
        DataTarget target;
        Uuid who{};  // ...of the entity: another may have its slot by then
        std::string_view objective() const { return std::string_view(words).substr(0, ends[0]); }
        void clear() {
            if (kind == kSays) source = {}, function = {};
            if (kind == kBar || kind == kData) line = {}, part = nullptr;
            kind = kNothing;
            came = nullptr;
            if (held) *held -= words.size(), held = nullptr;
            words.clear();
            ends.clear();
            if (UNLIKELY(words.capacity() > 4096)) words = {}, ends = {};
        }
    };
    struct Types {
        using Source = cmd::Source;
        using Line = KeptLines::Line;
        using Body = KeptLines::Body;
        using Write = Run::Write;
    };
    using Queue = run::Queue<Types, Run>;
    using Runner = run::Runner<Types>;

    explicit Run(Game& game) : g(game), lines(game.commands_, game.library_) {}

    // ---- who begins one. Where a run is under way - this game's, or another's that this game does something for - it is a part
    // of that, behind the command that runs now, and nothing has been done of it when this returns.
    //
    // Commands.performCommand. `wanted`: somebody asks what comes of it.
    Outcome line(const cmd::Source& source, std::string_view words, bool wanted);
    void call(std::string_view id, const cmd::Source& source);  // ServerFunctionManager.execute (Game::run_functions)
    void begin(Begun&& what);
    // What vanilla's own code throws where nobody expects it to: all of the run is over.
    void broke(std::string_view what);

    // ---- what the queue asks (run_queue.hpp)
    bool modify(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked,
                usize most);
    run::Came command(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool wanted);
    bool functions(const KeptLines::Line& line, u32 stage, const cmd::Source& source, bool forked);
    u32 called() const { return static_cast<u32>(called_.size()); }
    KeptLines::Body function(u32 i, const cmd::Source& source, bool forked);
    // FunctionCommand.modifySenderForExecution: it says nothing, and may do what a gamemaster may at the least.
    cmd::Source inner(cmd::Source source) const {
        source.silent = true;
        source.level = std::max(source.level, static_cast<u8>(cmd::kGamemasters));
        return source;
    }
    bool hears(const cmd::Source& source) const { return !source.silent; }
    void report(Write& w, const cmd::Source& source, const KeptLines::Body& function);
    void write(Write& w, bool success, i32 result);
    void out_of_commands();
    void out_of_room();

    // CommandSourceStack.handleError: of one of several that a line has forked into nobody is told.
    void wrong(const cmd::Source& source, const text::Text& why, bool forked) {
        if (!forked) g.command_failure(source, why);
    }

    // ---- what an argument stands for, to a source (server/commands/execute.cpp): what the commands ask as well
    // Coordinates.getPosition: "~" from where it stands, "^" along where it looks - from there, or from the eyes of who runs it
    // (its anchor).
    static void position(Game& g, const cmd::Source& s, const cmd::Coordinates& c, double (&out)[3]);
    // BlockPosArgument.getLoadedBlockPos, of a place that is known: what is wrong with it, by its key; null: nothing.
    static const char* not_loaded(Game& g, proto::BlockPos at);
    // BlockPredicateArgument's predicates: the block, and - if a tag was given - a block entity that saves as at least that
    // (NbtUtils.compareNbt).
    static bool matches(Game& g, const cmd::BlockArg& filter, proto::BlockPos at, world::BlockState state);
    // SummonCommand.createEntity: one of that type there, as `tag` has it, or as its class makes one. False: `why`.
    static bool summon(Game& g, u32 type, std::string_view name, const double (&at)[3], nbt::Tag tag, u32& slot, text::Text& why);

    Game& g;
    KeptLines lines;        // (these two first: what waits in the queue holds lines, and is counted)
    usize names_held_ = 0;  // see kMostNames
    Queue queue{*this};
    bool running = false;
    std::string broken;  // broke()
    // This game does something for another one's run: what is begun meanwhile goes there. Null: it does not.
    std::vector<Begun>* begun = nullptr;
    struct ForAnother {
        ForAnother(Run& run, std::vector<Begun>& list) : run_(run), before_(std::exchange(run.begun, &list)) {}
        ~ForAnother() { run_.begun = before_; }
        ForAnother(const ForAnother&) = delete;
        ForAnother& operator=(const ForAnother&) = delete;

      private:
        Run& run_;
        std::vector<Begun>* const before_;
    };

  private:
    void go();

    // ---- the stages (server/commands/execute.cpp)
    // Somebody a stage has found - whom its selector names, whose owner is asked for -, for the source at `of`: what of them
    // another source is made with.
    struct Whom {
        entity::Handle entity = 0;
        Uuid uuid{};
        double x = 0, y = 0, z = 0;
        float yaw = 0, pitch = 0, eyes = 0;
        u32 of = 0;
        u8 game = 0;
        bool player = false;
    };
    struct WhomThere;
    struct RelatedThere;
    struct Away;  // somebody a UUID means, who is not where it is known
    static Whom whom_at(const Game& g, u32 row, u32 of);
    static void whom_there(Game& g, WhomThere& ask);
    static void related_there(Game& g, RelatedThere& ask);
    static void find_there(Game& g, std::vector<Away>& ask);
    // EntityArgument.getOptionalEntities, for each of `who`: one's behind the other's, in the order each names them. No more than
    // `most` (and then not all).
    void whom(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out);
    void whom_everywhere(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out);
    // ...of one: is there anybody?
    bool anybody(const cmd::Selector& sel, const Runner& who);
    void related(cmd::Relation how, std::span<const Runner> who, std::vector<Whom>& out);
    void anchored(const cmd::Source& s, double (&out)[3]);  // EntityAnchorArgument.Anchor.apply(source)
    static void face(cmd::Source& s, const double (&from)[3], double x, double y, double z);  // CommandSourceStack.facing
    static void with_entity(cmd::Source& s, const Whom& w);                                   // ...withEntity
    void become(cmd::Stage stage, cmd::Source& s, const Whom& w, bool eyes);

    // What a stage or a condition asks of the level that a source is in, or does in it.
    enum class Answer : u8 { kNo, kYes, kWrong };
    struct Asked;
    static void ask_there(Game& g, Asked& ask);
    // For each of `who`, in answers_. `stage`: the line's; its number of them: the condition at its end. Of one alone: `why`,
    // what is wrong; `count`, how many it was.
    void ask_levels(const KeptLines::Line& line, u32 stage, std::span<Runner> who, text::Text* why, i32* count = nullptr);
    static Answer here(Game& g, const KeptLine::Part& part, cmd::Source& s, text::Text* why, i32& count);

    // ---- `execute store`
    // ScoreHolderArgument.getNames, or - `wildcard` - getNamesWithDefaultWildcard, of one source: behind `words`, each up to its
    // `ends`. Null: there are some; else what is said of it. (`one`: getName, the first of them.)
    const text::Text* score_names(const cmd::Value& v, const cmd::Source& who, bool wildcard, bool one, std::string& words,
                                  std::vector<u32>& ends);
    void store_scores(const Write& w, i32 value);  // (server/commands/run.cpp: both)
    struct DataThere {
        const Write* write;
        i32 value;
    };
    static void store_there(Game& g, DataThere& there);
    // ArgProvider.access: what an argument of `/data` means - `v`: its value, by whose type it is an entity's, a block's or a
    // storage's. Null: `target` in the game `game`, `who` of an entity.
    const text::Text* target_of(const cmd::Value& v, const Runner& who, DataTarget& target, u8& game, Uuid& entity);

    bool quick(const KeptLine& line, const cmd::Source& source, run::Came& came);  // (server/commands/quick.cpp)

    // ---- conditions (server/commands/conditions.cpp)
    void filter(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who);  // which of them go on
    run::Came tested(const KeptLines::Line& line, const cmd::Source& source, bool forked);
    // Either's question, asked as ask_levels does: of whichever game has what it is about.
    void consider(const KeptLines::Line& line, u32 stage, std::span<Runner> who, text::Text* why, i32* count);
    void ask_scores(const KeptLine::Part& part, std::span<const Runner> who, text::Text* why);
    void ask_them(const KeptLines::Line& line, u32 stage, std::span<Runner> who, text::Text* why, i32* count);
    struct OfThem;
    static void of_them_there(Game& g, OfThem& ask);
    static Answer regions(Game& g, proto::BlockPos start, proto::BlockPos end, proto::BlockPos to, bool masked, text::Text* why,
                          i32& count);
    static bool count_slots(Game& g, const KeptLine::Part& part, SlotHolder& of, const cmd::Source& s, text::Text* why,
                            i32& count);
    static i32 height(const Game& g, const world::Chunk& c, u32 kind, i32 x, i32 z);

    // ---- functions (server/commands/functions.cpp)
    struct ArgumentsThere {
        DataTarget target;
        const nbt::Path* path = nullptr;
        base::ByteBuf* out = nullptr;  // (answered) the compound, in the network form
        bool found = false;
        text::Text why;
    };
    bool arguments_of(const KeptLine::Part& part, const cmd::Source& source, text::Text& why);
    static void arguments_there(Game& g, ArgumentsThere& ask);
    // What functions() has found, until the last of them is asked for.
    std::vector<u32> called_;  // by their places in the library
    bool called_by_line_ = false;
    base::ByteBuf given_;
    nbt::Doc given_doc_;
    nbt::Tag arguments_{};  // no tag: none are given

    // How long all the names together are that wait to be written to: `execute as @e store result score @e` for ten thousand of
    // them is a hundred million names. More than this and the line is not carried out. (Vanilla ends when its memory does.)
    static constexpr usize kMostNames = usize{64} << 20;

    std::vector<Runner> next_;
    std::vector<Whom> found_;
    std::vector<u32> slots_;
    std::vector<Answer> answers_;
    std::vector<i32> counts_;
    std::string names_;
    std::vector<u32> name_ends_;
};

}  // namespace server
