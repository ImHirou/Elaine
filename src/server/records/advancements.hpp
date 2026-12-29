// SPDX-License-Identifier: GPL-3.0-or-later
// How far a player is with every advancement: PlayerAdvancements (docs/conventions/records.md, "Advancements").
//
// An advancement and a criterion are named by their numbers (tools/mcgen/advancement_data.py): the advancements that have a
// display come first, and an advancement's criteria are a range of the criteria's numbers. What each is, is `advancement`'s -
// which says it out of the program's own tables, those of the jar, or out of what a data pack has made of them
// (server/records/advancement_set.hpp).
//
//   award         Game::award_criterion: one criterion is met (PlayerAdvancements.award) - what is rewarded and announced follows
//   what listens  a criterion that is not met, of an advancement that is not done (registerListeners): `listening`. Per trigger
//                 there is one bit for all of its (Player::listens), which whatever happens is asked for first.
//   what is told  Game::flush_advancements (flushDirty), of whom something changed: once a tick, from Game::tell_advancements
#pragma once

#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/identifier.hpp"
#include PROTO_GEN_ADVANCEMENTS_HPP
#include PROTO_GEN_TRIGGERS_HPP

namespace text {
class Text;
}

namespace server {

namespace trigger = proto::gen::triggers;  // trigger::kInventoryChanged

// ---------------------------------------------------------------------------- the advancements there are

namespace criteria {
struct Rows;  // server/records/conditions.hpp
}
namespace packs {
struct Advancements;  // server/records/advancement_set.hpp
}

namespace advancement {

namespace gen = proto::gen::advancements;
inline constexpr u32 kCount = gen::kCount, kCriteria = gen::kCriteria;  // the jar's
inline constexpr u32 kNone = 0xFFFF;                                    // no advancement; no criterion
// The most bytes a criterion's name may have (a client reads no string of more than 32767 letters, of three bytes each at the
// most), and an advancement's id.
inline constexpr u32 kMostOfAName = 32767 / 3;
// What is said where the option players.advancements leaves them out, to whoever asks for one by name.
inline constexpr std::string_view kSwitchedOff = "Advancements are switched off on this server";

// What all of them are: where the rows of the tables lie, and how many there are. The program has one of these, over the tables
// that were made of the jar's files; a world whose packs touch any has another, which is a part of the packs' Library and whole
// by itself (packs::Advancements), numbered by the same rule. **A number means something with the tables it is a number in, and
// with no others**: a game has one of them at a time, all its players' progress is counted in it (Game::renumber_advancements),
// and what is kept or sent goes by names.
struct Tables {
    u32 count = 0, shown = 0;        // the advancements; the first so many have a display
    u32 criteria = 0, trees = 0;     // the criteria of all of them; the trees they are in
    const gen::Row* rows = nullptr;  // by advancement, and one more: where the last one ends
    const u8* bytes = nullptr;       // ...as update_advancements carries each
    const unsigned long long* requirements =
        nullptr;  // one of each must be met: a bit a criterion, from the advancement's first...
    // ...or, of one that has more of them than a word has bits (kWide), `requirements` lists from lists[requirement] on: each
    // members[lists[i]] .. members[lists[i + 1]], criteria by their numbers.
    const u32* lists = nullptr;
    const u16* members = nullptr;
    const u16* tree = nullptr;  // the trees one behind the other, each from its root down
    const gen::Tree* roots = nullptr;
    const u16* by_id = nullptr;
    const u16* advancement_of = nullptr;  // by criterion
    const u8* trigger_of = nullptr;
    const u16* name_of = nullptr;
    const std::string_view* names = nullptr;
    const criteria::Rows* asks = nullptr;        // what each criterion asks
    const packs::Advancements* packs = nullptr;  // null: these are the program's own
};
extern const Tables kOwn;  // the program's
// This thread's: a game's, which sets it as it takes a Library over (Game::Packs::finds). Whoever else asks - a worker that reads
// a pack's lines - has the program's own.
extern constinit thread_local const Tables* t_tables;
inline const Tables& tables() { return *t_tables; }

std::string_view id(u32 advancement);                     // "minecraft:story/mine_stone"
u32 find(const proto::Identifier& id);                    // ServerAdvancementManager.get; kNone
u32 find(const Tables& of, const proto::Identifier& id);  // ...among those of a Library that nobody has taken over yet
u32 find(std::string_view id);                            // ...of a text that may leave the namespace out
u32 parent(u32 advancement);                              // kNone: it is a root
bool shown(u32 advancement);                              // it has a display
u32 criterion(u32 advancement, std::string_view name);    // the number of its criterion of that name; kNone
std::string_view criterion_name(u32 criterion);           // "get_stone"
trigger::Trigger trigger_of(u32 criterion);               // what it listens to
u32 of(u32 criterion);                                    // whose it is
struct Range {
    u32 first, count;
};
Range criteria(u32 advancement);
// AdvancementRewards: points, and a recipe, by its number (server/records/recipe_book.hpp; kNone) - which is all that one of the
// jar's gives. What a data pack's gives besides points is in packs::Advancements::gifts, and here it is kNone.
struct Reward {
    i32 experience;
    u32 recipe;
};
Reward reward(u32 advancement);
std::span<const u16> all();  // ServerAdvancementManager.getAllAdvancements: by id, its path ahead of its namespace
std::span<const u16> below(u32 advancement);  // AdvancementCommands.addChildren: its children, each with its own behind it
std::span<const u8> wire(u32 advancement);    // as update_advancements carries it, its place in the tree included
text::Text name(u32 advancement);             // Advancement.name: "[Stone Age]" in its colour, or its id

}  // namespace advancement

// AdvancementVisibilityEvaluator.evaluateVisibility: which advancements of one tree a client is shown. The tree's nodes are
// 0 .. n, each behind its parent: `parent(i)` (advancement::kNone: the root), `shown(i)`, `hidden(i)` - what its display says -
// and `done(i)`. Each is told to `out(i, visible)`, whoever is below a node ahead of it.
template <class Parent, class Shown, class Hidden, class Done, class Out>
void evaluate_visibility(u32 n, const Parent& parent, const Shown& shown, const Hidden& hidden, const Done& done,
                         const Out& out) {
    static thread_local std::vector<u64> reached;  // isSelfOrDescendantDone, handed up. (Once it has grown: no allocation.)
    reached.assign((n + 63) / 64, 0);
    for (u32 i = n; i-- > 0;) {
        const u32 above = parent(i);
        bool visible = done(i) || (reached[i >> 6] >> (i & 63) & 1);
        if (visible && above != advancement::kNone) reached[above >> 6] |= 1ull << (above & 63);
        // evaluateVisiblityForUnfinishedNode: of it and the two above it (VISIBILITY_DEPTH) the first that says anything. One
        // that has no display hides (evaluateVisibilityRule asks for that before anything else), one that is done shows, one that
        // is hidden hides.
        u32 at = i;
        for (u32 up = 0; !visible && up <= 2 && at != advancement::kNone; ++up, at = parent(at)) {
            if (!shown(at)) break;
            if (done(at))
                visible = true;
            else if (hidden(at))
                break;
        }
        out(i, visible);
    }
}

// ---------------------------------------------------------------------------- one player's

class Advancements {
  public:
    // Of a player that is new: nothing is met, every criterion listens. Of the tables this thread has.
    Advancements();
    // Of a server that has none (the option players.advancements): nothing is met, nothing listens, and nothing makes it
    // otherwise. All who have none have this one between them, and no memory for it.
    static Advancements none();

    bool listening(u32 criterion) const { return has(state_->words(), criterion); }                // activeTriggers has it
    bool done(u32 advancement) const { return has(state_->words() + state_->done, advancement); }  // AdvancementProgress.isDone
    bool met(u32 criterion) const { return has(state_->words() + state_->met, criterion); }        // CriterionProgress.isDone
    // ...getObtained, in milliseconds: of one that is met.
    i64 met_at(u32 criterion) const { return state_->times()[criterion] >> kWithin; }
    bool begun(u32 advancement) const;               // AdvancementProgress.hasProgress
    bool begun() const;                              // ...of any
    u64 listens() const { return state_->listens; }  // a bit a trigger: some criterion of it listens
    // Whether anything of it that some criterion asks about is another than when this was last asked of that trigger: before that
    // whoever asks for nothing but advancements is answered as it was (criteria::of_advanced).
    bool to_be_asked(u32 trigger) {
        const u64 its = u64{1} << trigger, was = state_->other;
        state_->other = was & ~its;
        return (was & its) != 0;
    }
    const advancement::Tables& of() const { return *state_->of; }  // whose numbers these are

    // PlayerAdvancements.award, but for what comes of it to others (Game::award_criterion): the criterion is met, and who
    // listened for it - of an advancement that is done with it, for any of its criteria - listens no more. kDone: it is that that
    // did it. `nth`: as the how-manieth of all that are awarded at this time (`news` tells them in that order).
    enum class Award : u8 { kNothing, kMet, kDone };
    Award award(u32 criterion, i64 now_ms, u32 nth = 0);
    // PlayerAdvancements.revoke. False: it was not met.
    bool revoke(u32 criterion);

    // PlayerAdvancements.flushDirty: what there is to tell its client, and that is told then. False: nothing at all.
    struct News {
        bool reset = false;                         // isFirstPacket: whatever its client had is forgotten
        std::vector<u16> added, removed, progress;  // by number, in the order one of vanilla's sets hands them out
        std::vector<std::pair<i64, u16>> came;      // (`progress` as it is put in order)
    };
    bool news(News& out);
    // Its client has nothing of it yet, or has what was before a `/reload`: what it is told next is all there is.
    bool to_be_told_all() const { return state_->first_packet; }

    // setSelectedTab, of an advancement: a root that has a display, or none. True: it is another tab than it was.
    bool select_tab(u32 advancement);
    u32 tab() const { return state_->tab; }  // kNone: none

    // It is on its game's list of those of whom something changed (Game::note_advancements), whom the list of the game it goes to
    // has to take over.
    bool noted = false;

    // ---- as the player's file keeps it (PlayerData::advancements): bytes that begin with a version of their own; none: a new
    // player's.
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);

    // PlayerAdvancements.reload: the same progress in the tables this thread has now, as its file has it - whole seconds, and
    // nothing of what is no more -, and its client is to be told all of it anew. False: these are the tables it is of already.
    bool renumber();

  private:
    static constexpr u32 kWithin = 20;  // State::times: the bits below its milliseconds

    // One piece of memory: this, and behind it as many words as its tables ask for.
    struct State {
        const advancement::Tables* of;
        std::shared_ptr<const packs::Advancements> keeps;  // ...if they are not the program's, for as long as this is there
        u64 listens;                                       // `listening` != 0, a bit a trigger
        u64 other;                                         // to_be_asked, a bit a trigger
        u32 met, done, visible, changed, trees, at;        // where in words() each begins; `open` is the first
        u16 listening[trigger::kCount];                    // how many criteria of each trigger listen
        u16 tab;                                           // lastSelectedTab
        u8 buckets;                                        // progressChanged's table: two to the power of this
        bool first_packet;                                 // isFirstPacket

        // open     who listens: not met, and what it is a criterion of not done
        // met      (and a word more: an advancement's criteria are read as 64 bits from any place on)
        // done     what is asked of its criteria is met: worked out when one of them changes
        // visible  what its client has
        // changed  progressChanged
        // trees    rootsToUpdate, a bit a tree
        // at       CriterionProgress.obtained, a word a criterion, of those that are met: nobody writes the others. The
        //          milliseconds, and in the kWithin bits below them which of all that was awarded in that one it was - for
        //          nothing, for a time has the room.
        u64* words() { return reinterpret_cast<u64*>(this + 1); }
        const u64* words() const { return reinterpret_cast<const u64*>(this + 1); }
        i64* times() { return reinterpret_cast<i64*>(words() + at); }
        const i64* times() const { return reinterpret_cast<const i64*>(words() + at); }
    };
    static_assert(trigger::kCount <= 64 && alignof(State) >= alignof(u64) && sizeof(State) % sizeof(u64) == 0);

    static State* nobodys();  // everybody's who has none: read from every thread, and never written
    static State* made(const advancement::Tables& of);
    void changes(u32 advancement);  // to_be_asked
    void begin();                   // nothing is met: all but the times, which are left as they are
    bool is_none() const { return state_.get() == nobodys(); }
    explicit Advancements(State* of) : state_(of) {}
    struct Free {
        void operator()(State* s) const;
    };

    static bool has(const u64* bits, u32 i) { return (bits[i >> 6] >> (i & 63) & 1) != 0; }
    u32 criterion_words() const { return (state_->of->criteria + 63) / 64; }
    u32 advancement_words() const { return (state_->of->count + 63) / 64; }
    template <class Do>
    void each_met(u32 advancement, Do&& todo) const;  // todo(criterion), of its criteria those that are met
    bool complete(u32 advancement) const;
    i64 came(u32 advancement) const;
    void listen(u32 criterion);
    void unlisten(u32 criterion);
    void look_at_tree(u32 advancement);

    // (34 KB a player of the jar's, most of it never touched: it moves with the player and is not copied)
    std::unique_ptr<State, Free> state_;
};

// update_advancements (ClientboundUpdateAdvancementsPacket).
struct UpdateAdvancements {
    static constexpr u32 kId = proto::ids::play::cb::kUpdateAdvancements;
    const Advancements::News& news;
    const Advancements& of;
    bool show;  // showAdvancements: what is done with it slides in at the corner of the screen
    usize bound() const;
    u8* encode(u8* p) const;
};

// The last of them that was framed, for whoever is told the very same next (AGENTS.md, "Serialize once"): `/recipe give @a *` has
// 395 KB for each, `/advancement grant @a everything` 463, and to deflate those is three milliseconds. Everybody who is given the
// same stands one behind the other, so the last is enough.
//
// (The recipe book has BookFrames for the same end, and they stay two: that one is asked by two sets of bits what a packet would
// say, and writes it only if nobody has had it. What this says - which, how far, when - is as long as the packet is: it is
// written, and compared.)
class AdvancementFrame {
  public:
    void write(base::ByteBuf& out, i32 threshold, const UpdateAdvancements& packet);
    void forget_a_long_one();  // ...and the memory it took is given back

    u32 framed = 0;  // how many were not the last one's

  private:
    static constexpr u32 kKept = 64u << 10;
    base::ByteBuf bodies_[2];  // the last one's, and room for the next
    u32 last_ = 0;             // which is which
    base::ByteBuf frame_;
    i32 threshold_ = 0;
};

}  // namespace server
