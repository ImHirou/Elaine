// SPDX-License-Identifier: GPL-3.0-or-later
// The lines a game has read, and the functions they are of - docs/conventions/command-execution.md, "Read once".
//
// A data pack runs the same lines thousands of times a second, a command block its own with every tick, and to read one takes a
// hundred times what it takes to run it. So each is read once: those of a function are kept for as long as that version of the
// packs is what there is, a command block's beside its command (ReadLine), any other by its text for as long as it comes again.
// Every game keeps its own: a value may hold a stack, whose components are a thread's (item::Patches).
//
// What is kept of a line is small: its nodes are names and pointers, and a value - a cmd::Value is some seven hundred bytes - is
// one for all lines of the packs that have the same words in the same kind of place: "@s", "~ ~ ~", an objective.
#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/command.hpp"
#include "server/commands/errand.hpp"
#include "server/commands/macros.hpp"
#include "server/commands/read_line.hpp"
#include "server/commands/run_queue.hpp"
#include "server/packs/library.hpp"

namespace server {

// One selector of a line, as its place in the line has it.
struct LineSelector {
    const cmd::Selector* sel = nullptr;
    bool players_only = false;  // PlayerArgument, EntityArgument.players: findPlayers
    bool single = false;        // one is wanted: of more, nothing is done to any
    bool about = true;          // whom it names the command does something to; else it only reads where they are, or who
    // The command asks of whom it names only who they are (`/bossbar set <id> players`), which the list of who is online says of
    // a player in any dimension: Game::asks, name_listed.
    bool listed = false;
    // The line takes stacks from whom it names (`/item ... from entity`): out of which of their slots.
    const SlotSource* from = nullptr;
    // ...or reads all they have (`/data ... from entity`, a text that shows it): what they save as comes with who they are
    // (cmd::Named::stacks).
    bool tag = false;
    bool tags = false;  // ...or reads the tags of whom it names (`/tag ... list`)
};

// A line that was read: ContextChain.
struct KeptLine {
    // What stands in front of its command: a stage and its arguments, in their order.
    struct Part : cmd::Onward {
        const cmd::Value* v[4] = {};
        std::vector<u64> set;  // `if biome`: those it means, a bit each
    };
    LineName name;
    std::string own;  // its words, where nobody else has them
    std::vector<Part> parts;
    // ---- its command: the nodes behind the last of those
    cmd::Handler run = nullptr;
    void* user = nullptr;
    Part last;             // of a condition that ends the line, of `function` and `return`: what they are. Else Stage::kNothing
    u32 begins = 0;        // where in the words it does
    bool in_turn = false;  // one about who may come in: those are done in the order they were typed (access.md)
    // It takes stacks from somewhere (`/item ... from`), draws them (`/loot`) or takes tags (`/data modify ... from`), for
    // everybody it gives them to.
    bool brings_stacks = false;
    // It is about what the server has one of and any game may write, whatever its level: whoever has the run carries it out.
    bool of_server = false;
    // One of those a pack runs a thousand times a tick (server/commands/quick.cpp).
    enum class Quick : u8 { kNo, kSet, kAdd, kRemove, kGet, kReset, kOperation };
    Quick quick = Quick::kNo;
    std::vector<cmd::Invocation::Step> steps;
    std::vector<LineSelector> selectors;
    std::vector<std::shared_ptr<const cmd::Value>> values;  // what all of it points to

    // ---- as a run asks for it (server/commands/run_queue.hpp)
    u32 stages() const { return static_cast<u32>(parts.size()); }
    run::Way way(u32 i) const {
        const cmd::Stage s = parts[i].stage;
        return s == cmd::Stage::kNothing      ? run::Way::kPass
               : s == cmd::Stage::kReturnRun  ? run::Way::kReturnRun
               : s == cmd::Stage::kIfFunction ? run::Way::kIfFunction
                                              : run::Way::kModify;
    }
    bool forks(u32 i) const { return parts[i].forks; }
    bool wanted(u32 i) const { return parts[i].wanted; }
    run::End end() const {
        return last.stage == cmd::Stage::kReturn       ? run::End::kReturn
               : last.stage == cmd::Stage::kReturnFail ? run::End::kReturnFail
               : last.stage == cmd::Stage::kFunction   ? run::End::kFunction
               : last.stage == cmd::Stage::kTrace      ? run::End::kTrace
                                                       : run::End::kCommand;
    }
    i32 value() const { return last.v[0]->integer; }  // of `return <value>`
    std::string_view text() const { return name.words; }
    void clear();
};

class KeptLines;

// What a call of a function runs (InstantiatedFunction): its lines, each read when it is first come to - or, of one that was
// filled in, there from the start.
struct KeptBody {
    KeptLines* home = nullptr;
    std::shared_ptr<const packs::Library> library;  // (a run that has begun goes on with the packs it began with)
    u32 function = 0;
    std::string called;  // its name; of one that was filled in, with the parameters' hash behind it
    mutable std::vector<run::Ref<KeptLine>> lines;

    u32 size() const { return static_cast<u32>(lines.size()); }
    const run::Ref<KeptLine>& line(u32 i) const;
    std::string_view name() const { return called; }
    const std::string& id() const { return library->functions->all[function].id; }  // CommandFunction.id
    void clear();
};

class KeptLines {
  public:
    using Line = run::Ref<KeptLine>;
    using Body = run::Ref<KeptBody>;

    // `packs`: where the game has them - another version stands there after a reload.
    KeptLines(const cmd::Registry& registry, const std::shared_ptr<const packs::Library>& packs)
        : registry_(registry), packs_(packs) {}
    KeptLines(const KeptLines&) = delete;
    KeptLines& operator=(const KeptLines&) = delete;

    // A line by its words, as a source of that permission may write it. None: it is no command, and `why` says so. `beside`: who
    // says it keeps there what was read, and is asked first.
    Line read(std::string_view words, u8 level, cmd::Error& why, ReadLine* beside = nullptr);
    // ...by its name, for another game: which has read it, so it is one.
    Line find(const LineName& name);
    // CommandFunction.instantiate: a function of the packs there are now, by its place among them. `arguments`: a compound, or no
    // tag at all. None: it is a macro, and cannot be filled in - FunctionInstantiationException, whose message is `why` -, or
    // `thrown` is what vanilla's own code throws there, which nobody catches.
    Body function(u32 index, nbt::Tag arguments, text::Text& why, std::string& thrown);
    // The tree of commands, or the packs, may be others than they were: what was read of the old ones is let go of then. (Whoever
    // is asked for a line looks by itself. The game does when it is given other packs: one that runs no line would keep the old
    // ones.)
    void look();
    u32 edition() { return look(), edition_; }  // another whenever either is
    // What a macro asks for by name; nothing: it is none.
    const std::vector<std::string>& parameters(u32 index) {
        look();
        return known(index).parameters;
    }

  private:
    friend struct KeptBody;
    // MacroFunction: what is put together of its lines and what it is called with. Those of the last few calls are kept.
    static constexpr usize kFilled = 8;  // MAX_CACHE_ENTRIES
    struct Function {
        Body plain;  // PlainTextFunction; of a macro its lines that are none
        std::vector<std::string> parameters;
        std::vector<macros::Template> templates;  // of its lines that begin with '$', in their order; empty: it is no macro
        struct Filled {
            std::vector<std::string> values;
            Body body;
        };
        std::vector<Filled> filled;  // the last that was asked for at the end
    };
    static constexpr u32 kSets = 64, kWays = 4;
    static constexpr usize kLongest = 4096;              // of a line that is kept by its words
    static constexpr usize kHeaviest = usize{64} << 10;  // ...and what is read of it: a line may be five hundred stages
    static bool may_be_kept(const Line& line);
    struct Known {
        Line line;
        u64 used = 0;
    };

    Function& known(u32 index);
    Body lines_of(u32 index, std::string called);  // ...of one of its, none of them read yet
    Line keep(std::string_view words, u8 level, bool share, cmd::Error& why);
    const Line& line_of(const KeptBody& body, u32 i);
    std::shared_ptr<const cmd::Value> value_of(cmd::Value&& v, std::string_view words, u8 level, bool share);

    const cmd::Registry& registry_;
    const std::shared_ptr<const packs::Library>& packs_;
    run::Pool<KeptLine> lines_;
    run::Pool<KeptBody> bodies_;
    // ---- of the packs and the tree as they are
    u32 version_ = ~0u;
    u32 edition_ = 0;
    std::shared_ptr<const packs::Library> library_;
    std::vector<std::unique_ptr<Function>> functions_;  // by their place in the library; null: not called yet
    Known known_[kSets * kWays];
    u64 uses_ = 0;
    std::unordered_map<std::string, std::weak_ptr<const cmd::Value>> values_;  // of functions, by what they are and their words
    std::string key_;
};

// The selectors of a command in the order they stand in it, a message's own among them - the same count in every game, which is
// what the lists go by that are handed from one to another (server/commands/errand.hpp).
void selectors_of(std::span<const cmd::Invocation::Step> steps, std::vector<LineSelector>& out);

}  // namespace server
