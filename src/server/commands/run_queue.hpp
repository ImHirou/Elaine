// SPDX-License-Identifier: GPL-3.0-or-later
// A run's order: ExecutionContext and what it queues (net.minecraft.commands.execution and .tasks) -
// docs/conventions/command-execution.md, "A run".
//
// Which line comes behind which, what a `return` throws away, who is told what a command came to, and the two limits: that is all
// that is here. What a line does is its Host's (server/commands/run.cpp; a made-up one in
// tests/unit/commands/run_queue_test.cpp).
//
// Vanilla's queue is entries of a frame and an action. What an action queues goes in front of what waits, in its order; before
// each entry it is asked whether any commands are left. Here it is a stack, whose top is the front, and what vanilla makes an
// object for - each line of a function, each source of a command - is a place in an entry that comes back for the next. One
// thing is not done as it stands there, because a function of a hundred lines would go through the queue three hundred times: **a
// line is carried out where it is come to**, and so is its command, for each source, as long as nothing is queued by it. What
// vanilla would have in the queue below - the rest of the function - is `under_` meanwhile: put there the moment anything has to
// lie on it, gone with a `return`. Nobody can tell: between the two nothing else would have been taken out of the queue.
#pragma once

#include <algorithm>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "base/types.hpp"

namespace server::run {

// ---------------------------------------------------------------------------- what is shared

// Something that several entries have a part in: counted, by the one thread a run is at a time, and used again when nobody has
// it any more, with the memory it has. `T::clear` lets go of what it holds.
template <class T>
class Pool;

template <class T>
class Ref {
  public:
    Ref() = default;
    Ref(std::nullptr_t) {}
    Ref(const Ref& o) : it_(o.it_) {
        if (it_) ++it_->refs;
    }
    Ref(Ref&& o) noexcept : it_(std::exchange(o.it_, nullptr)) {}
    Ref& operator=(Ref o) noexcept {
        std::swap(it_, o.it_);
        return *this;
    }
    ~Ref() {
        if (it_ && --it_->refs == 0) it_->home->give(it_);
    }
    explicit operator bool() const { return it_ != nullptr; }
    T& operator*() const { return it_->of; }
    T* operator->() const { return &it_->of; }
    bool operator==(const Ref&) const = default;

  private:
    friend class Pool<T>;
    struct Box {
        T of;
        u32 refs = 0;
        Pool<T>* home = nullptr;
        Box* next = nullptr;  // (of those that are given back: Pool::give)
    };
    Box* it_ = nullptr;
};

template <class T>
class Pool {
  public:
    Ref<T> make() {
        if (free_.empty()) {
            all_.push_back(std::make_unique<typename Ref<T>::Box>());
            all_.back()->home = this;
            free_.push_back(all_.back().get());
        }
        Ref<T> r;
        r.it_ = free_.back();
        free_.pop_back();
        r.it_->refs = 1;
        return r;
    }
    usize out() const { return all_.size() - free_.size(); }
    // Nobody has any of them: the memory they are goes too, where they are more than so many. How much that was.
    usize trim(usize most) {
        if (LIKELY(all_.size() <= most) || out() != 0) return 0;
        const usize bytes = all_.size() * sizeof(Box);
        std::vector<Box*>().swap(free_);
        std::vector<std::unique_ptr<Box>>().swap(all_);
        return bytes;
    }

  private:
    friend class Ref<T>;
    using Box = typename Ref<T>::Box;
    // One may hold the next, and that one the next: a function that calls itself makes a chain of callbacks as long as a run may
    // be. So what is given back while another is cleared waits until that is done, and no chain is a call inside of a call.
    void give(Box* b) {
        b->next = std::exchange(given_, b);
        if (clears_) return;
        clears_ = true;
        while (Box* const one = given_) {
            given_ = one->next;
            one->of.clear();
            free_.push_back(one);
        }
        clears_ = false;
    }
    std::vector<std::unique_ptr<Box>> all_;
    std::vector<Box*> free_;
    Box* given_ = nullptr;
    bool clears_ = false;
};
// A list is used again with the memory it has, but for one that was very long.
template <class V>
void empty(V& list, usize bytes = usize{64} << 10) {
    list.clear();
    if (UNLIKELY(list.capacity() * sizeof(typename V::value_type) > bytes)) V().swap(list);
}

// ---------------------------------------------------------------------------- what a line is, to the queue

// A stage of a line (ContextChain.Stage.MODIFY): what becomes of its sources there.
enum class Way : u8 {
    kPass,        // nothing: `run`, an alias
    kModify,      // another list of them (RedirectModifier)
    kReturnRun,   // `return run` (ReturnCommand.ReturnFromCommandCustomModifier)
    kIfFunction,  // `if function` (ExecuteCommand.ExecuteIfFunctionCustomModifier)
};
// Its last: what is run for each that is left.
enum class End : u8 {
    kCommand,
    kReturn,      // `return <value>` (ReturnValueCustomExecutor)
    kReturnFail,  // `return fail` (ReturnFailCustomExecutor)
    kFunction,    // `function` (FunctionCommand.FunctionCustomExecutor)
    kTrace,       // `debug function` (DebugCommand.TraceCustomExecutor)
};

// What a command came to: what its callback is told (CommandResultCallback.onResult).
struct Came {
    bool success = false;
    i32 result = 0;
};

// Who follows a run line by line: `/debug function` (TraceCallbacks). It is gone when the run is over (close).
class Tracer {
  public:
    virtual ~Tracer() = default;
    virtual void on_command(u32 depth, std::string_view line) = 0;
    virtual void on_return(u32 depth, std::string_view line, i32 result) = 0;
    // What CommandSourceStack.handleError is given, who runs the line silent or not: the host says it, where it says what is
    // wrong. Of a line that has forked that is a function there is not, or too many sources, and never what is wrong with a stage
    // or the command itself: ContextChain (runModifier, runExecutable) keeps that to itself then.
    virtual void on_error(std::string_view message) = 0;
    virtual void on_call(u32 depth, std::string_view function, u32 lines) = 0;
    // One of those that are followed is about to be called: "output.println(function.id())" (DebugCommand.TraceCustomExecutor).
    virtual void on_traced(std::string_view) {}
};

// ---------------------------------------------------------------------------- who runs it, and who is told
//
// `T` names what is the Host's own:
//
//   Source   who runs a line (CommandSourceStack, without its callback)
//   Line     a handle of a line that was read: line->stages(), ->way(stage), ->forks(stage), ->wanted(stage) (of `if function`:
//            `if`, and not `unless`), ->end(), ->value() (of `return <value>`), ->text()
//   Body     a handle of a function's lines (InstantiatedFunction): body->size(), ->line(i), ->name()
//   Write    what a callback of its own does (Told::kHost); has clear(), which keeps the memory it has
//   Purse    what a line may spend, all of its stages and sources together: one is made as a line is come to, and lies with what
//            waits of that line while others run. The host finds it in purse() whenever it is asked for something of a line.

template <class T>
struct Told;
// CommandSourceStack, with its callback. None: CommandResultCallback.EMPTY.
template <class T>
struct Runner {
    typename T::Source source;
    Ref<Told<T>> told;
};
template <class T>
struct List {
    std::vector<Runner<T>> of;
    void clear() { empty(of); }
};
struct Sum {  // FunctionCommand's Accumulator
    bool any = false;
    i32 all = 0;
    void clear() { *this = {}; }
};
// CommandResultCallback: a value and no closure, so that what it writes can be carried out by the game that has it.
template <class T>
struct Told {
    enum Kind : u8 {
        kBoth,  // chain: `first`, then `then`
        kAdd,   // into `sum`
        kPick,  // `if function`: from->of[which] is one of those that go on, if the function came to a number - or, not `wanted`,
                // to nought
        kHost,  // `write`, then `then`
    };
    Kind kind = kHost;
    bool wanted = false;
    u32 which = 0;
    Ref<Told> first, then;
    Ref<Sum> sum;
    Ref<List<T>> from, into;
    typename T::Write write{};
    void clear() {
        first = {}, then = {}, sum = {}, from = {}, into = {};
        write.clear();
    }
};

// ---------------------------------------------------------------------------- the queue
//
// What it asks of its Host:
//
//   modify(line, stage, who, original, forked, most) -> bool
//                               the stage, for all of `who`: what is left of them, or what they have become. False: the line is
//                               over, and who had to be told has been. No list comes to `most`: "command.forkLimit".
//   command(line, source, forked, wanted) -> Came
//                               What is wrong with it is not said yet, but put by for
//   say_wrong(source)           which comes behind its callback (ContextChain.runExecutable tells that, and throws then)
//   functions(line, stage, source, forked) -> bool
//                               the functions that a stage or (stage == line->stages()) the command names, for that source, and
//                               the arguments they are given. False: there are none, or something is wrong, and that has been
//                               said. How many: called() - and function(i, source, forked): one, its macros filled in; none:
//                               that cannot be, and has been said.
//   traces(line, source, forked, returns, write) -> bool
//                               `debug function`, for that source: the functions it names - called() - and who follows the run
//                               from here on (trace()). False: it cannot be, and that has been said. `write` is to say what was
//                               followed, once that is done.
//   traced(i, source, write) -> Body        ...one of them; none: a macro, which is given nothing to fill it in, and that has
//                               been said. (A host without `debug function` has neither of the two.)
//   followed(source) -> Source  who runs their lines
//   inner(source) -> Source     who runs the lines of a function that this source has called (modifySenderForExecution)
//   hears(source) -> bool       whether that source is told what a function it calls returns (not CommandSourceStack.isSilent)
//   report(write, source, body)             ...and `write` is to do that
//   write(write, success, result)
//   stops(work) -> bool         asked ahead of each command, each call, and each stage of so many sources: is all of it to end?
//   out_of_commands(), out_of_room()        the log
template <class T, class Host>
class Queue {
  public:
    using Source = typename T::Source;
    using Line = typename T::Line;
    using Body = typename T::Body;
    using Purse = typename T::Purse;
    using Runner = run::Runner<T>;
    using List = run::List<T>;
    using Told = run::Told<T>;
    using Callback = Ref<Told>;

    // More entries, calls, sources and callbacks than this at once and the run is over (ExecutionContext.MAX_QUEUE_DEPTH, which
    // is ten million there, of entries alone: a gigabyte).
    static constexpr usize kMostQueued = 1'000'000;
    // What a run took it gives back behind itself, but for so much: callbacks; of the others each; bytes of the queue itself.
    static constexpr usize kKeptTold = 2048, kKeptOthers = 64, kKeptBytes = usize{1} << 20;

    explicit Queue(Host& host, usize most_queued = kMostQueued) : host_(host), most_queued_(most_queued) {}

    // ---- Commands.executeCommandInContext: queueInitialCommandExecution and queueInitialFunctionCall. Where a run is under way
    // it is a part of that, and comes behind the command that runs now.
    void begin(Line line, Source source, Callback told = {}) {
        Entry e(Entry::kLine, top());
        e.line = std::move(line);
        e.who = alone({std::move(source), std::move(told)});
        fresh_.push_back(std::move(e));
    }
    void begin(Body body, Source source, Callback told = {}) {
        Ref<Calls> calls = calls_.make();
        calls->who = alone({std::move(source), {}});
        calls->of.push_back({Call::kFunction, false, 0, std::move(body), std::move(told), {}});
        push_calls(std::move(calls), top());
    }
    // runCommandQueue: until there is nothing more, or no more commands may be run.
    void run(i32 commands, i32 forks) {
        quota_ = given_ = std::max(1, commands);
        most_ = std::min(static_cast<usize>(std::max(forks, 0)), most_queued_);
        room_ = true, over_ = false;
        for (;;) {
            if (UNLIKELY(over_)) break;
            // (pushNewCommands: the first of them comes to lie on top)
            while (!fresh_.empty()) stack_.push_back(std::move(fresh_.back())), fresh_.pop_back();
            if (UNLIKELY(!room_)) {
                host_.out_of_room();
                break;
            }
            if (UNLIKELY(quota_ <= 0)) {
                host_.out_of_commands();
                break;
            }
            if (stack_.empty()) break;
            Entry e = std::move(stack_.back());
            stack_.pop_back();
            depth_ = e.frame.depth;
            execute(e);
        }
        empty(stack_, kKeptBytes), empty(fresh_, kKeptBytes);
        queued_ = 0, depth_ = 0;
        under_ = nullptr;
        in_ = {}, typed_ = {};
        tracer_.reset();
        let_go_ = told_.trim(kKeptTold) + lists_.trim(kKeptOthers) + sums_.trim(kKeptOthers) + calls_.trim(kKeptOthers);
    }
    // All of it ends here and now, and nobody is told anything more: what vanilla's own code throws goes through everything up to
    // who began it ("catch (Exception)" of Commands.performCommand and ServerFunctionManager.execute). Called by the host out of
    // `command` or `write`.
    void end() { over_ = true, quota_ = 0; }
    // How many commands the last run was (all it might have been, of one that ended so).
    u64 ran() const { return static_cast<u64>(given_ - std::max(quota_, 0)); }

    Callback both(const Callback& first, const Callback& then) {  // CommandResultCallback.chain
        if (!first) return then;
        if (!then) return first;
        Callback c = told_.make();
        c->kind = Told::kBoth, c->first = first, c->then = then;
        return c;
    }
    // One that writes something - its `write`, which is the host's to fill in -, and tells `then`. None: there is no room for one
    // more, and the run is over.
    Callback writes(Callback then = {}) {
        if (UNLIKELY(told_.out() >= most_queued_)) return room_ = false, Callback();
        Callback c = told_.make();
        c->kind = Told::kHost, c->then = std::move(then);
        return c;
    }

    // That of the line which is being carried out. (It stays where it is: who is given it has each line's in turn.)
    Purse& purse() { return purse_; }

    Tracer* tracer() const { return tracer_.get(); }
    void trace(std::unique_ptr<Tracer> tracer) { tracer_ = std::move(tracer); }
    // Whatever is kept between two runs is memory and nothing else.
    bool holds_nothing() const { return told_.out() + lists_.out() + sums_.out() + calls_.out() == 0; }
    // How many bytes the last run took that nobody keeps.
    usize let_go() const { return let_go_; }
    // What is being carried out: a function by its name, or the line that somebody typed.
    std::string_view at() const { return in_ ? in_->name() : typed_ ? typed_->text() : std::string_view(); }

  private:
    // Frame: how deep; who is told what it returned; and what of the queue goes when it does (FrameControl): whatever is on top
    // and at least `discard` deep.
    struct Frame {
        u32 depth = 0, discard = 0;
        Callback back;
    };
    // What a command that is `function` queues, for all its sources: one behind the other in one frame.
    struct Call {
        enum Kind : u8 {
            kFunction,  // CallFunction, by who->of[which]
            kFall,      // FallthroughTask: none of them has returned
            kSum,       // "if (accumulator.anyResult) originalCallback.onSuccess(accumulator.sum)"
            kTraced,    // kFunction, which `debug function` has called
        };
        Kind kind = kFall;
        bool parent = false;  // returnParentFrame: what it returns ends the frame it is called in
        u32 which = 0;
        Body body{};
        Callback back;
        Ref<Sum> sum;
    };
    struct Calls {
        std::vector<Call> of;
        Ref<List> who;
        void clear() { empty(of), who = {}; }
    };
    struct Entry {
        enum Kind : u8 {
            kLine,      // BuildContexts.TopLevel: `line`, for who->of[0]
            kBody,      // ContinuationTask over a function's entries: its lines from `at` on, for who->of[which]
            kCommands,  // ContinuationTask over ExecuteCommand: the command of `line`, for each of `who` from `at` on
            kGoOn,      // BuildContexts.Continuation: `line` from the stage `at` on, for `who`; `original`: who began it
            kCalls,     // `calls` from `at` on
            kCall,   // ...of which there is one, a function: its lines, once that has been paid for. Its frame is its own already
            kTests,  // IsolatedCall, for each of `who` from `at` on: which of `calls` returns what
        };
        Entry(Kind k, Frame f) : kind(k), frame(std::move(f)) {}
        Kind kind;
        bool forked = false, returns = false;  // ChainModifiers
        bool wanted = false;                   // kTests
        u32 at = 0, which = 0;
        Frame frame;
        Line line{};
        Body body{};
        Ref<List> who, original, into;
        Ref<Calls> calls;
        Purse purse{};  // kCommands, kGoOn: what is left to the line
    };

    // ExecutionContext.createTopFrame
    Frame top() const { return depth_ == 0 ? Frame{} : Frame{depth_ + 1, depth_ + 1, {}}; }
    Ref<List> alone(Runner r) {
        Ref<List> l = lists_.make();
        l->of.push_back(std::move(r));
        return l;
    }
    // Is there room for so many more? If there is not the run ends with what it is at (handleQueueOverflow).
    bool room_for(usize more) {
        if (UNLIKELY(told_.out() + queued_ + stack_.size() + fresh_.size() + more > most_queued_)) room_ = false;
        return room_;
    }
    // incrementCost
    void spend(usize work) {
        --quota_;
        if (UNLIKELY(host_.stops(work))) end();
    }
    void push_calls(Ref<Calls> calls, Frame f) {
        room_for(calls->of.size());
        queued_ += calls->of.size();
        Entry e(Entry::kCalls, std::move(f));
        e.calls = std::move(calls);
        fresh_.push_back(std::move(e));
    }

    // Frame.discard. (One that is carried out where it was come to has what is under it neither here nor there: that is the
    // front of vanilla's queue.)
    void discard(u32 depth) {
        if (under_) {
            if (under_->frame.depth < depth) return;
            under_ = nullptr;
        }
        while (!stack_.empty() && stack_.back().frame.depth >= depth) {
            if (const Entry& e = stack_.back(); e.kind == Entry::kCalls) queued_ -= e.calls->of.size() - e.at;
            stack_.pop_back();
        }
    }
    void settle() {
        if (under_) stack_.push_back(std::move(*std::exchange(under_, nullptr)));
    }

    // (`then` leads as far as functions have called one another, `first` no further than one line has stages.)
    void tell(const Callback& c, bool success, i32 result) {
        for (const Callback* at = &c; *at && LIKELY(!over_); at = &(*at)->then) {
            Told& t = **at;
            switch (t.kind) {
                case Told::kBoth: tell(t.first, success, result); break;
                case Told::kAdd: t.sum->any = true, t.sum->all = java_add(t.sum->all, result); break;
                case Told::kPick:
                    if ((result != 0) == t.wanted) t.into->of.push_back(t.from->of[t.which]);
                    break;
                case Told::kHost: host_.write(t.write, success, result); break;
            }
        }
    }

    void execute(Entry& e) {
        switch (e.kind) {
            case Entry::kLine:
                in_ = {}, typed_ = e.line;
                line(e.line, e.who->of[0], e.frame);
                break;
            case Entry::kBody: lines(e); break;
            case Entry::kCommands:
                purse_ = e.purse;
                commands(e.line, e.who, e.at, e.frame, e.forked);
                break;
            case Entry::kGoOn:
                purse_ = e.purse;
                go(e.line, e.at, e.who, e.original->of[0], e.frame, e.forked, e.returns);
                break;
            case Entry::kCalls: calls(e); break;
            case Entry::kCall:  // CallFunction.execute
                spend(1);
                if (UNLIKELY(over_)) return;
                if (UNLIKELY(tracer_ != nullptr)) tracer_->on_call(e.frame.depth - 1, e.body->name(), e.body->size());
                e.kind = Entry::kBody;
                if (UNLIKELY(quota_ <= 0)) return stack_.push_back(std::move(e));  // (run() says that there are none left)
                lines(e);
                break;
            case Entry::kTests: test(e); break;
        }
    }

    // A function's lines, one after the other, until something has to come before the next.
    void lines(Entry& e) {
        // (The entry may be put on the stack, or thrown away, while a line of it runs.)
        const Body body = e.body;
        const Ref<List> who = e.who;
        const Frame frame = e.frame;
        const Runner& runs = who->of[e.which];
        in_ = body;
        for (const u32 n = body->size(); e.at < n;) {
            const Line at = body->line(e.at++);
            const bool more = e.at < n;
            under_ = more ? &e : nullptr;
            line(at, runs, frame);
            const bool still = std::exchange(under_, nullptr) != nullptr;
            if (!more || !still) return;
            if (!fresh_.empty() || quota_ <= 0 || UNLIKELY(!room_)) return stack_.push_back(std::move(e));
        }
    }

    // BuildContexts.TopLevel, BuildContexts.Unbound
    void line(const Line& l, const Runner& r, const Frame& f) {
        if (UNLIKELY(tracer_ != nullptr)) tracer_->on_command(f.depth, l->text());
        purse_ = Purse();
        if (LIKELY(l->stages() == 0)) {
            if (LIKELY(l->end() == End::kCommand)) return command(l, r, f, false);
            if (l->end() == End::kFunction) return call(l, {&r, 1}, f, false, false);
        }
        go(l, 0, alone(r), r, f, false, false);
    }

    // BuildContexts.execute, from a stage on.
    void go(const Line& l, u32 stage, Ref<List> who, const Runner& original, const Frame& f, bool forked, bool returns) {
        for (; stage < l->stages(); ++stage) {
            forked |= l->forks(stage);
            switch (l->way(stage)) {
                case Way::kPass: break;
                case Way::kModify:
                    spend(who->of.size());
                    if (UNLIKELY(over_) || !host_.modify(l, stage, who->of, original, forked, most_)) return;
                    if (UNLIKELY(!room_for(who->of.size()))) return;
                    break;
                case Way::kReturnRun:
                    if (who->of.empty()) {
                        if (returns) fall(f);
                        return;
                    }
                    // (Queued in vanilla, as the one thing in front of what is left: gone on with here, if any commands are.)
                    discard(f.discard);
                    returns = true;
                    if (quota_ <= 0) return;
                    break;
                case Way::kIfFunction: return if_function(l, stage, std::move(who), original, f, forked, returns);
            }
        }
        if (who->of.empty()) {
            if (returns) fall(f);
            return;
        }
        switch (l->end()) {
            case End::kReturn:
            case End::kReturnFail: {
                const bool good = l->end() == End::kReturn;
                const i32 value = good ? l->value() : 0;
                for (const Runner& r : who->of) {
                    tell(r.told, good, value);
                    tell(f.back, good, value);
                    discard(f.discard);
                }
                return;
            }
            case End::kFunction: return call(l, who->of, f, forked, returns);
            case End::kCommand: break;
            case End::kTrace: return traces(l, who->of, f, forked, returns);
        }
        if (returns) {  // "returningSource = currentSources.get(0)": it, and no other
            who->of.erase(who->of.begin() + 1, who->of.end());
            who->of[0].told = both(who->of[0].told, f.back);
        }
        if (quota_ > 0) commands(l, who, 0, f, forked);
    }

    // `function`, for each of them: they are queued one behind the other, in one frame.
    void call(const Line& l, std::span<const Runner> who, const Frame& f, bool forked, bool returns) {
        Ref<Calls> c = calls_.make();
        c->who = lists_.make();
        for (const Runner& r : who) {
            function(l, r, f, forked, returns, *c);
            if (UNLIKELY(!room_ || over_)) return;
        }
        if (c->of.empty()) return;
        if (c->of.size() != 1 || c->of[0].kind != Call::kFunction || UNLIKELY(!fresh_.empty()))
            return push_calls(std::move(c), f);
        // (What a pack's lines call is one function for one source, as a rule. Nothing else is queued by this line, so it comes
        // to lie on the rest of the function right here.)
        if (UNLIKELY(!room_for(1))) return;
        Call& one = c->of[0];
        Entry e(Entry::kCall, {f.depth + 1, one.parent ? f.discard : f.depth + 1, std::move(one.back)});
        e.body = std::move(one.body), e.who = std::move(c->who), e.which = one.which;
        settle();
        stack_.push_back(std::move(e));
    }

    // The command for each of them, until one of them has queued something - which comes before the next.
    void commands(const Line& l, const Ref<List>& who, u32 at, const Frame& f, bool forked) {
        for (const usize n = who->of.size();;) {
            command(l, who->of[at], f, forked);
            if (++at == n) return;
            if (quota_ > 0 && fresh_.empty()) continue;
            settle();
            Entry e(Entry::kCommands, f);
            e.line = l, e.who = who, e.at = at, e.forked = forked, e.purse = purse_;
            return stack_.push_back(std::move(e));
        }
    }

    // ExecuteCommand.execute
    void command(const Line& l, const Runner& r, const Frame& f, bool forked) {
        spend(1);
        if (UNLIKELY(over_)) return;
        const Came came = host_.command(l, r.source, forked, static_cast<bool>(r.told));
        tell(r.told, came.success, came.success ? came.result : 0);
        // (What the callback throws goes where the error would have gone: nobody hears of that one then.)
        if (!came.success && LIKELY(!over_)) host_.say_wrong(r.source);
        // (ContextChain.runExecutable returns 1 for a success of one of many. An error of one alone is the tracer's by itself.)
        if (UNLIKELY(tracer_ != nullptr) && (came.success || forked))
            tracer_->on_return(f.depth, l->text(), !came.success ? 0 : forked ? 1 : came.result);
    }

    void fall(const Frame& f) {
        Ref<Calls> c = calls_.make();
        c->of.push_back({});
        push_calls(std::move(c), f);
    }

    // FunctionCommand.FunctionCustomExecutor.runGuarded, in CustomCommandExecutor.WithErrorHandling.run
    void function(const Line& l, const Runner& r, const Frame& f, bool forked, bool returns, Calls& c) {
        if (!host_.functions(l, l->stages(), r.source, forked)) return tell(r.told, false, 0);
        const u32 n = host_.called(), by = static_cast<u32>(c.who->of.size());
        c.who->of.push_back({host_.inner(r.source), {}});
        // queueFunctionsAsReturn: of the first that returns. queueFunctionsNoReturn: of the one there is; of several where nobody
        // asks, of each; and else what all of them came to together, if any of them came to anything.
        Callback back = returns ? both(r.told, f.back) : r.told;
        Ref<Sum> sum;
        if (!returns && n > 1 && r.told) {
            sum = sums_.make();
            back = told_.make();
            back->kind = Told::kAdd, back->sum = sum;
        }
        bool whole = true;
        for (u32 i = 0; i < n && whole; ++i) {
            if (UNLIKELY(!room_for(c.of.size() + c.who->of.size()))) return;
            Body body = host_.function(i, r.source, forked);
            if (UNLIKELY(over_)) return;
            whole = static_cast<bool>(body);
            if (!whole) break;  // (FunctionInstantiationException: those before it are queued and stay so)
            Callback its = back;
            if (host_.hears(r.source)) {  // decorateOutputIfNeeded
                its = writes(back);
                if (UNLIKELY(!its)) return;
                host_.report(its->write, r.source, body);
            }
            c.of.push_back({Call::kFunction, returns, by, std::move(body), std::move(its), {}});
        }
        if (whole && returns) c.of.push_back({});
        if (whole && sum) c.of.push_back({Call::kSum, false, by, {}, r.told, sum});
        if (!whole) tell(r.told, false, 0);
    }

    // `debug function`, for each of them - of whom the first alone is followed.
    void traces(const Line& l, std::span<const Runner> who, const Frame& f, bool forked, bool returns) {
        Ref<Calls> c = calls_.make();
        c->who = lists_.make();
        for (const Runner& r : who) {
            if constexpr (requires { &Host::traces; }) trace(l, r, forked, returns, *c);
            if (UNLIKELY(!room_ || over_)) return;
        }
        if (!c->of.empty()) push_calls(std::move(c), f);
    }
    // DebugCommand.TraceCustomExecutor.runGuarded, in CustomCommandExecutor.WithErrorHandling.run. What a function that is
    // followed returns as a whole nobody is told: "CommandResultCallback.EMPTY".
    void trace(const Line& l, const Runner& r, bool forked, bool returns, Calls& c) {
        const Callback says = writes();
        if (UNLIKELY(!says)) return;
        if (!host_.traces(l, r.source, forked, returns, says->write)) return tell(r.told, false, 0);
        const u32 n = host_.called(), by = static_cast<u32>(c.who->of.size());
        // (Its callback stays with the source, where `function` clears it: each line of what is followed tells it what it came
        // to.)
        c.who->of.push_back({host_.followed(r.source), r.told});
        const Ref<Sum> sum = sums_.make();
        sum->any = true;
        for (u32 i = 0; i < n; ++i) {
            if (UNLIKELY(!room_for(c.of.size() + c.who->of.size()))) return;
            Body body = host_.traced(i, r.source, says->write);
            if (UNLIKELY(over_)) return;
            if (!body) continue;
            sum->all = java_add(sum->all, static_cast<i32>(body->size()));
            c.of.push_back({Call::kTraced, false, by, std::move(body), {}, {}});
        }
        c.of.push_back({Call::kSum, false, by, {}, says, sum});
    }

    void calls(Entry& e) {
        const Ref<Calls> keep = e.calls;
        for (Calls& c = *keep; e.at < c.of.size();) {
            Call& call = c.of[e.at++];
            --queued_;
            if (call.kind == Call::kSum) {
                if (call.sum->any) tell(call.back, true, call.sum->all);
                continue;
            }
            if (call.kind == Call::kFall) {
                tell(e.frame.back, false, 0);
                queued_ -= c.of.size() - e.at;
                return discard(e.frame.discard);
            }
            if (UNLIKELY(call.kind == Call::kTraced && tracer_ != nullptr)) tracer_->on_traced(call.body->name());
            // CallFunction.execute
            spend(1);
            if (UNLIKELY(over_)) return;
            if (UNLIKELY(tracer_ != nullptr)) tracer_->on_call(e.frame.depth, call.body->name(), call.body->size());
            const u32 depth = e.frame.depth + 1;
            Entry body(Entry::kBody, {depth, call.parent ? e.frame.discard : depth, std::move(call.back)});
            body.body = std::move(call.body);
            body.who = c.who, body.which = call.which;
            if (e.at < c.of.size()) stack_.push_back(std::move(e));
            return stack_.push_back(std::move(body));
        }
    }

    // ExecuteCommand.scheduleFunctionConditionsAndTest
    void if_function(const Line& l, u32 stage, Ref<List> who, const Runner& original, const Frame& f, bool forked, bool returns) {
        if (!host_.functions(l, stage, original.source, forked)) return;
        const u32 n = host_.called();
        if (n == 0) return;
        Ref<Calls> each = calls_.make();
        for (u32 i = 0; i < n; ++i) {
            Body body = host_.function(i, original.source, forked);
            if (UNLIKELY(over_)) return;
            if (!body) break;  // (said, and gone on with those before it: there is no `return` in vanilla's handler)
            each->of.push_back({Call::kFunction, true, 0, std::move(body), {}, {}});
        }
        Ref<List> kept = lists_.make();
        Entry on(Entry::kGoOn, f);
        on.line = l, on.at = stage + 1, on.who = kept, on.original = alone(original), on.forked = forked, on.returns = returns;
        on.purse = purse_;
        if (!who->of.empty()) {
            Entry tests(Entry::kTests, f);
            tests.wanted = l->wanted(stage);
            tests.calls = std::move(each), tests.who = std::move(who), tests.into = std::move(kept);
            fresh_.push_back(std::move(tests));
        }
        fresh_.push_back(std::move(on));
    }
    // IsolatedCall.execute, for the next of them.
    void test(Entry& e) {
        const u32 i = e.at++;
        const u32 depth = e.frame.depth + 1;
        Callback pick = told_.make();
        pick->kind = Told::kPick, pick->wanted = e.wanted, pick->which = i, pick->from = e.who, pick->into = e.into;
        Ref<Calls> c = calls_.make();
        c->who = alone({host_.inner(e.who->of[i].source), {}});
        for (const Call& f : e.calls->of) c->of.push_back({Call::kFunction, true, 0, f.body, pick, {}});
        c->of.push_back({});
        if (e.at < e.who->of.size()) stack_.push_back(std::move(e));
        push_calls(std::move(c), {depth, depth, std::move(pick)});
    }

    Host& host_;
    const usize most_queued_;
    Pool<Told> told_;
    Pool<List> lists_;
    Pool<Sum> sums_;
    Pool<Calls> calls_;
    std::vector<Entry> stack_, fresh_;  // commandQueue; newTopCommands
    Entry* under_ = nullptr;            // the rest of the function whose line is being carried out
    Body in_{};                         // at()
    Line typed_{};
    Purse purse_{};
    i32 quota_ = 0;      // commandQuota
    i32 given_ = 0;      // ...as the run began
    usize most_ = 0;     // forkLimit
    usize queued_ = 0;   // the calls that wait, in all entries
    u32 depth_ = 0;      // currentFrameDepth
    bool room_ = true;   // ...not queueOverflow
    bool over_ = false;  // end()
    usize let_go_ = 0;
    std::unique_ptr<Tracer> tracer_;
};

}  // namespace server::run
