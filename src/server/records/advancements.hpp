// SPDX-License-Identifier: GPL-3.0-or-later
// How far a player is with every advancement: PlayerAdvancements (docs/conventions/records.md, "Advancements").
//
// An advancement and a criterion are named by their numbers (tools/mcgen/advancement_data.py): the advancements that have a
// display come first, and an advancement's criteria are a range of the criteria's numbers. What each is, is `advancement`'s.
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

namespace advancement {

namespace gen = proto::gen::advancements;
inline constexpr u32 kCount = gen::kCount, kCriteria = gen::kCriteria;
inline constexpr u32 kNone = 0xFFFF;  // no advancement; no criterion
// What is said where the option players.advancements leaves them out, to whoever asks for one by name.
inline constexpr std::string_view kSwitchedOff = "Advancements are switched off on this server";

std::string_view id(u32 advancement);                   // "minecraft:story/mine_stone"
u32 find(const proto::Identifier& id);                  // ServerAdvancementManager.get; kNone
u32 find(std::string_view id);                          // ...of a text that may leave the namespace out
u32 parent(u32 advancement);                            // kNone: it is a root
bool shown(u32 advancement);                            // it has a display
u32 criterion(u32 advancement, std::string_view name);  // the number of its criterion of that name; kNone
std::string_view criterion_name(u32 criterion);         // "get_stone"
trigger::Trigger trigger_of(u32 criterion);             // what it listens to
u32 of(u32 criterion);                                  // whose it is
struct Range {
    u32 first, count;
};
Range criteria(u32 advancement);
// AdvancementRewards, as far as any advancement of the pack goes: there is no loot in them and no function, and one recipe at the
// most (gen_advancements.py stops at anything else).
struct Reward {
    i32 experience;  // points
    u32 recipe;      // by its number (server/records/recipe_book.hpp); kNone
};
Reward reward(u32 advancement);
std::span<const u16> all();                   // ServerAdvancementManager.getAllAdvancements: by id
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
    u64 reached[(advancement::kCount + 63) / 64] = {};  // isSelfOrDescendantDone, handed up
    DCHECK(n <= advancement::kCount);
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
    Advancements();  // of a player that is new: nothing is met, every criterion listens
    // Of a server that has none (the option players.advancements): nothing is met, nothing listens, and nothing makes it
    // otherwise. All who have none have this one between them, and no memory for it.
    static Advancements none();

    bool listening(u32 criterion) const { return has(state_->now.open, criterion); }  // activeTriggers has it
    bool done(u32 advancement) const { return has(state_->now.done, advancement); }   // AdvancementProgress.isDone
    bool met(u32 criterion) const { return has(state_->now.met, criterion); }         // CriterionProgress.isDone
    // ...getObtained, in milliseconds: of one that is met.
    i64 met_at(u32 criterion) const { return state_->met_at[criterion] >> kWithin; }
    bool begun(u32 advancement) const { return met_of(advancement) != 0; }  // AdvancementProgress.hasProgress
    bool begun() const;                                                     // ...of any
    u64 listens() const { return state_->now.listens; }                     // a bit a trigger: some criterion of it listens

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

    // setSelectedTab, of an advancement: a root that has a display, or none. True: it is another tab than it was.
    bool select_tab(u32 advancement);
    u32 tab() const { return state_->now.tab; }  // kNone: none

    // It is on its game's list of those of whom something changed (Game::note_advancements), whom the list of the game it goes to
    // has to take over.
    bool noted = false;

    // ---- as the player's file keeps it (PlayerData::advancements): bytes that begin with a version of their own; none: a new
    // player's.
    void save(base::ByteBuf& out) const;
    bool load(std::span<const u8> bytes);

  private:
    static constexpr u32 kWords = (advancement::kCount + 63) / 64;
    static constexpr u32 kCriterionWords = (advancement::kCriteria + 63) / 64;
    static constexpr u32 kWithin = 20;  // State::met_at: the bits below its milliseconds

    struct Now {
        u64 open[kCriterionWords];       // who listens: not met, and what it is a criterion of not done
        u64 met[kCriterionWords + 1];    // (a word more: an advancement's criteria are read as 64 bits from any place on)
        u64 done[kWords];                // what is asked of its criteria is met: worked out when one of them changes
        u64 visible[kWords];             // what its client has
        u64 changed[kWords];             // progressChanged
        u64 listens;                     // `listening` != 0, a bit a trigger
        u16 listening[trigger::kCount];  // how many criteria of each trigger listen
        u16 tab;                         // lastSelectedTab
        u8 trees;                        // rootsToUpdate, a bit a tree
        u8 buckets;                      // progressChanged's table: two to the power of this
        bool first_packet;               // isFirstPacket
    };
    static_assert(advancement::gen::kRoots <= 8 && trigger::kCount <= 64);
    struct State {
        Now now;
        // CriterionProgress.obtained, of those that are met: nobody writes the others. The milliseconds, and in the kWithin bits
        // below them which of all that was awarded in that one it was - for nothing, for a time has the room.
        i64 met_at[advancement::kCriteria];
    };

    static State* nobodys();  // everybody's who has none: read from every thread, and never written
    bool is_none() const { return state_.get() == nobodys(); }
    explicit Advancements(State* of) : state_(of) {}
    struct Free {
        void operator()(State* s) const {
            if (s != nobodys()) delete s;
        }
    };

    static const Now& fresh();
    static bool has(const u64* bits, u32 i) { return (bits[i >> 6] >> (i & 63) & 1) != 0; }
    u64 met_of(u32 advancement) const;  // which of its criteria are met: a bit each, from its first
    bool complete(u32 advancement) const;
    i64 came(u32 advancement) const;
    void listen(u32 criterion);
    void unlisten(u32 criterion);

    // (34 KB a player, most of it never touched: it moves with the player and is not copied)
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
