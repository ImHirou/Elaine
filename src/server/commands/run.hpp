// SPDX-License-Identifier: GPL-3.0-or-later
// A run as a game has it: what server/commands/run_queue.hpp puts in its order is done here - in the game that began it, and
// wherever a line of it reaches. docs/conventions/command-execution.md, "A run".
//
//   server/commands/run.cpp        who begins one; the command at the end of a line; what a callback writes
//   server/commands/execute.cpp    the stages of `/execute`
//   server/commands/whom.cpp       ...whom a selector in one of them names, and whose scores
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
#include "server/items/loot_level.hpp"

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
            kTraces,  // DebugCommand.TraceCustomExecutor: what was followed, to who asked (`says`), and in which file (`words`)
        };
        Kind kind = kNothing;
        bool result = false;
        bool quiet = false;  // kScores: nobody hears of the line, and the players are told of the score as the loop ends
        u8 game = 0;         // kData: the dimension the target is in
        // kData: the target. An entity by its UUID as well, for another may have its slot by then; a storage is `words`.
        DataTarget::Kind of = DataTarget::kStorage;
        u32 slot = 0;
        proto::BlockPos pos{};
        Uuid who{};
        Outcome* came = nullptr;
        KeptLines::Line line;  // `part` is one of its
        const KeptLine::Part* part = nullptr;
        std::string words;
        std::vector<u32> ends;
        usize* held = nullptr;  // Run::names_held_, of which `words` is a part
        // kSays. (Of a line that somebody typed: a source is as large as all the rest.)
        struct Says {
            cmd::Source source;
            KeptLines::Body function;  // (kTraces: the one there was, if it was one alone)
            i32 functions = 0;         // kTraces: how many
        };
        std::unique_ptr<Says> says;
        std::string_view objective() const { return std::string_view(words).substr(0, ends[0]); }
        void clear() {
            if (kind == kSays || kind == kTraces) says.reset();
            if (kind == kBar || kind == kData) line = {}, part = nullptr;
            kind = kNothing;
            came = nullptr;
            if (held) *held -= words.size(), held = nullptr;
            words.clear();
            ends.clear();
            if (UNLIKELY(words.capacity() > 256)) words = {}, ends = {};
        }
    };
    // What a line may ask of the packs' and the jar's tables, conditions and numbers. Game::loot_work_ points at the queue's for
    // as long as a run lasts: in this game, and in one that does something for a line of it (Game::have).
    struct Purse : LootWork {
        Purse() : LootWork{kWorkOfALine} {}
    };
    struct Types {
        using Source = cmd::Source;
        using Line = KeptLines::Line;
        using Body = KeptLines::Body;
        using Write = Run::Write;
        using Purse = Run::Purse;
    };
    using Queue = run::Queue<Types, Run>;
    using Runner = run::Runner<Types>;

    explicit Run(Game& game) : g(game), lines(game.commands_, game.library_) {}

    // ---- who begins one. Where a run is under way - this game's, or another's that this game does something for - it is a part
    // of that, behind the command that runs now, and nothing has been done of it when this returns.
    //
    // Commands.performCommand. `wanted`: somebody asks what comes of it.
    Outcome line(const cmd::Source& source, std::string_view words, bool wanted, ReadLine* beside);
    void call(u32 function, const cmd::Source& source);  // ServerFunctionManager.execute (Game::run_functions): by its place
    void begin(Begun&& what);
    // What vanilla's own code throws where nobody expects it to: all of the run is over.
    void broke(std::string_view what);

    // ---- what the queue asks (run_queue.hpp)
    bool modify(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked,
                usize most);
    run::Came command(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool wanted);
    void say_wrong(const cmd::Source& source) {
        if (LIKELY(!fault)) return;
        wrong(source, *fault, false);
        fault.reset();
    }
    bool functions(const KeptLines::Line& line, u32 stage, const cmd::Source& source, bool forked);
    u32 called() const { return static_cast<u32>(called_.size()); }
    KeptLines::Body function(u32 i, const cmd::Source& source, bool forked);
    // FunctionCommand.modifySenderForExecution: it says nothing, and may do what a gamemaster may at the least. One that a trace
    // hears goes on saying it (withSuppressedOutput: "this.silent || this.source.alwaysAccepts()" is left as it is).
    cmd::Source inner(cmd::Source source) const {
        if (LIKELY(source.told != cmd::Source::kTrace)) source.silent = true;
        source.level = std::max(source.level, static_cast<u8>(cmd::kGamemasters));
        return source;
    }
    bool hears(const cmd::Source& source) const { return !source.silent; }
    void report(Write& w, const cmd::Source& source, const KeptLines::Body& function);
    void write(Write& w, bool success, i32 result);
    // The server stops, and what a run is at is not waited for: a pack may have made it as long as it likes. And one that holds
    // the tick for ten seconds is told of, once: whose clients time out wants to know why.
    bool stopping() const { return g.shared_.stopping() && !last; }
    // Nobody asks on then, for the next of a stage's sources - nor once the line has asked more than it may. Of the game that
    // asks, and of one that is asked (`goes_on`: the `last` of whose run it is).
    static bool enough(const Game& g, bool goes_on) { return (g.shared_.stopping() && !goes_on) || Tables::come_to_an_end(g); }
    bool stops(usize work) {
        if (stopping()) return stopped(), true;
        if (UNLIKELY((worked_ += work) >= kWorkALook)) look_at_the_clock();
        return false;
    }
    void out_of_commands();
    void out_of_room();
    // The line has asked for more than it may, and nobody has said so yet: whoever asks this does, once for all of its sources,
    // and of a line that has forked as well.
    bool overspent() {
        LootWork& purse = queue.purse();
        return UNLIKELY(purse.spent && !purse.told) && (purse.told = true);
    }

    // ---- `/debug function` (server/commands/debug.cpp)
    struct Tracer;
    bool traced() const { return UNLIKELY(queue.tracer() != nullptr); }
    bool traces(const KeptLines::Line& line, const cmd::Source& source, bool forked, bool returns, Write& write);
    KeptLines::Body traced(u32 i, const cmd::Source& source, Write& write);
    cmd::Source followed(cmd::Source source) const;
    void to_the_trace(const cmd::Source& source, const text::Text& message);  // CommandSource.sendSystemMessage of the tracer
    void answered_later(const cmd::Source& source);

    // CommandSourceStack.handleError: of one of several that a line has forked into nobody is told but who follows the run.
    void wrong(const cmd::Source& source, const text::Text& why, bool forked) {
        if (UNLIKELY(put_off)) return;
        if (traced()) queue.tracer()->on_error(why.plain());
        if (!forked) g.command_failure(source, why);
    }

    // ---- what an argument stands for, to a source (server/commands/execute.cpp): what the commands ask as well
    // Coordinates.getPosition: "~" from where it stands, "^" along where it looks - from there, or from the eyes of who runs it
    // (its anchor).
    static void position(Game& g, const cmd::Source& s, const cmd::Coordinates& c, double (&out)[3]);
    // SummonCommand.createEntity: one of that type there, as `tag` has it, or as its class makes one. False: `why`.
    static bool summon(Game& g, u32 type, std::string_view name, const double (&at)[3], nbt::Tag tag, u32& slot, text::Text& why);

    Game& g;
    KeptLines lines;        // (these two first: what waits in the queue holds lines, and is counted)
    usize names_held_ = 0;  // see kMostNames
    Queue queue{*this};
    bool running = false;
    u64 commands = 0;    // how many have been run here, in all runs there were
    bool last = false;   // the server stops, and this game does what it still has to (Game::run_last_lines)
    std::string broken;  // broke()
    Fault fault;         // what is wrong with the command that was run last, for say_wrong
    // The line that somebody types (Game::Packs::run_typed), for as long as nothing of it is done: where it looks for somebody by
    // their name in the dimensions, and they are online and in none, all of it is put off (Packs::waits_for). Null: something is
    // done, or nobody has typed it.
    struct Typed {
        const cmd::Source* source;
        std::string_view line;
        u64 since_ms;  // when it was typed
        usize place;   // among those that wait, where it waits again
    };
    const Typed* typed = nullptr;
    bool put_off = false;  // it is: nothing more of it is run, nothing is said, and nobody is told what it came to
    // (What this game does for another's run in the middle of its own is no part of its line.)
    bool undone() const { return UNLIKELY(typed != nullptr) && begun == nullptr; }
    void something_is_done() {
        if (begun == nullptr) typed = nullptr;
    }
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
    // ServerLevel.getHeight, of a column whose chunk is here (Game::Here::surface asks it too). `kind`: of cmd::kHeightmaps.
    static i32 height(const Game& g, const world::Chunk& c, u32 kind, i32 x, i32 z);

    // The heightmap of a chunk that is in the world (Heightmap.Types: conditions.cpp has their numbers). Asked by a data pack's providers too (Game::Here).
    static i32 height(const Game& g, const world::Chunk& c, u32 kind, i32 x, i32 z);

  private:
    void go();
    void empty_all();
    void stopped();
    void look_at_the_clock();
    // So many commands, or sources of a stage, between two looks at the clock: some fifty microseconds of the least there is.
    static constexpr usize kWorkALook = 1024;
    usize worked_ = 0;
    u64 began_ns_ = 0;
    bool told_of_ = false;
    bool broken_off_ = false;  // the server stops, and it did not come to its end
    u64 trace_ = 0;            // the number of the last trace: that of the run it is at, while anybody follows it

    // ---- the stages (server/commands/execute.cpp)
    // Somebody a stage has found - whom its selector names, whose owner is asked for -, for the source at `of`: what of them
    // another source is made with.
    struct Whom {
        entity::Handle entity = 0;
        Uuid uuid{};
        double x = 0, y = 0, z = 0;
        u64 listed = 0;  // of a player: Player::listed_ns
        float yaw = 0, pitch = 0, eyes = 0;
        u32 of = 0;
        u8 game = 0;
        bool player = false;
    };
    struct Piece {  // what one game says of whom one source's selector names there: these, drawn of `all`
        const Whom* at = nullptr;
        u32 n = 0, all = 0;
    };
    struct SelvesThere;
    struct WhomThere;
    struct AnybodyThere;
    struct RelatedThere;
    struct Away;  // somebody a UUID means, who is not where it is known
    bool stage_of(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked,
                  usize most);
    static Whom whom_at(const Game& g, u32 row, u32 of);
    static Whom whom_at(const Game& g, const Gone& gone, u32 of);
    static u32 names_here(Game& g, const cmd::Selector& sel, const cmd::Source& s, u32 of, bool whole, std::vector<u32>& slots,
                          std::vector<Whom>& out);
    static void selves_there(Game& g, SelvesThere& ask);
    static void whom_there(Game& g, WhomThere& ask);
    static void anybody_there(Game& g, AnybodyThere& ask);
    static void related_there(Game& g, RelatedThere& ask);
    static void find_there(Game& g, std::vector<Away>& ask);
    // EntityArgument.getOptionalEntities, for each of `who`: one's behind the other's, in the order each names them. No more than
    // `most` (and then not all).
    void whom(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out);
    void whom_anywhere(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out);
    void selves(std::span<const Runner> who, std::vector<Whom>& out);
    usize lot_of(const cmd::Selector& sel, std::span<const Runner> who, u32 first, bool whole, usize most,
                 std::vector<Whom>& out);
    void put_together(const cmd::Selector& sel, const cmd::Source& s, std::span<const Piece> pieces, bool whole, u32 of,
                      std::vector<Whom>& out);
    // ...is there anybody, for each of them? In answers_.
    void anybody(const cmd::Selector& sel, std::span<const Runner> who);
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
    // storage's. Null: `target` in the game `game`, `entity` of one.
    const text::Text* target_of(const cmd::Value& v, const Runner& who, DataTarget& target, u8& game, Uuid& entity);

    bool quick(const KeptLine& line, const cmd::Source& source, run::Came& came);  // (server/commands/quick.cpp)

    // ---- conditions (server/commands/conditions.cpp)
    void filter(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who);  // which of them go on
    run::Came tested(const KeptLines::Line& line, const cmd::Source& source, bool forked);
    // Either's question, asked as ask_levels does: of whichever game has what it is about.
    void consider(const KeptLines::Line& line, u32 stage, std::span<Runner> who, text::Text* why, i32* count);
    void ask_scores(const KeptLine::Part& part, std::span<const Runner> who, text::Text* why);
    void ask_them(const KeptLines::Line& line, u32 stage, std::span<Runner> who, text::Text* why, i32* count);
    void ask_some(const KeptLines::Line& line, u32 stage, std::span<Runner> who, Answer* answers, text::Text* why, i32* count);
    struct OfThem;
    static void of_them_there(Game& g, OfThem& ask);
    static Answer regions(Game& g, proto::BlockPos start, proto::BlockPos end, proto::BlockPos to, bool masked, text::Text* why,
                          i32& count);
    static bool count_slots(Game& g, const KeptLine::Part& part, SlotHolder& of, const cmd::Source& s, text::Text* why,
                            i32& count);

    // ---- functions (server/commands/functions.cpp)
    struct ArgumentsThere {
        DataTarget target;
        const nbt::Path* path = nullptr;
        std::span<const std::string> names;  // what is asked for: of a compound of megabytes a macro wants a word or two
        base::ByteBuf* out = nullptr;        // (answered) the compound with those of them it has, in the network form
        bool found = false;
        text::Text why;
    };
    bool arguments_of(const KeptLine::Part& part, const cmd::Source& source, text::Text& why);
    static void arguments_there(Game& g, ArgumentsThere& ask);
    // What functions() has found, until the last of them is asked for: by their places in the packs it has found them in, which
    // are kept with them - to find out what they are given another game may have to be waited for.
    std::vector<u32> called_;
    std::shared_ptr<const packs::Library> called_of_;
    std::vector<std::string> wants_;  // what their macros ask for, by name
    bool called_by_line_ = false;
    base::ByteBuf given_;
    nbt::Doc given_doc_;
    nbt::Tag arguments_{};  // no tag: none are given

    // How long all the names together are that wait to be written to: `execute as @e store result score @e` for ten thousand of
    // them is a hundred million names. More than this and the line is not carried out. (Vanilla ends when its memory does.)
    static constexpr usize kMostNames = usize{64} << 20;

    // The blocks of `blocks_motion_in_heightmap` as the packs have it (height): of KeptLines::edition().
    std::vector<bool> stops_;
    u32 stops_of_ = 0;

    std::vector<Runner> next_;
    std::vector<Whom> found_;
    std::vector<u32> slots_;
    std::vector<Answer> answers_;
    std::vector<i32> counts_;
    std::string names_;
    std::vector<u32> name_ends_;
};

}  // namespace server
