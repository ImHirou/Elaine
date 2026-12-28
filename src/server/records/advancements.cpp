// SPDX-License-Identifier: GPL-3.0-or-later
// Advancements (docs/conventions/records.md, "Advancements").
#include "server/records/advancements.hpp"
#include "server/entities/enchantment_effects.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "proto/wire.hpp"
#include "server/commands/run.hpp"
#include "server/game.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/advancement_set.hpp"
#include "server/records/conditions.hpp"
#include "server/records/criteria.hpp"
#include "text/text.hpp"

#include PROTO_GEN_ADVANCEMENT_TABLES_HPP

namespace server {

using namespace proto;
using text::Color;
using text::Text;

namespace {

namespace table = proto::gen::advancements;
using advancement::tables;

template <class Do>
void each_bit(u64 bits, u32 from, Do&& todo) {
    for (; bits; bits &= bits - 1) todo(from + static_cast<u32>(std::countr_zero(bits)));
}
void set_bit(u64* bits, u32 i) { bits[i >> 6] |= 1ull << (i & 63); }
void clear_bit(u64* bits, u32 i) { bits[i >> 6] &= ~(1ull << (i & 63)); }

// How many buckets a HashSet has that so many were put into, as a power of two: sixteen, and twice as many whenever more than
// three quarters of that are in it. (HashSet.clear leaves it as many as it had.)
u8 buckets_for(usize n, u8 buckets = 4) {
    while (n * 4 > usize{3} << buckets) ++buckets;
    return buckets;
}

// The order in which a HashSet has what was put into it one by one: by buckets, and in a bucket as they came. A client sees it:
// it lays out the tabs of its advancements in the order it was sent the roots, and what is done slides in at the corner of its
// screen in the order of the map it reads the progress into - by buckets again, and in one as they were sent.
void in_the_order_of_a_set(const advancement::Tables& of, std::vector<u16>& all, u8 buckets) {
    if (all.size() < 2) return;
    const u32 mask = (1u << buckets) - 1;
    std::stable_sort(all.begin(), all.end(),
                     [mask, rows = of.rows](u16 a, u16 b) { return (rows[a].hash & mask) < (rows[b].hash & mask); });
}
void in_the_order_of_a_set(const advancement::Tables& of, std::vector<u16>& all) {
    in_the_order_of_a_set(of, all, buckets_for(all.size()));
}

constexpr i64 kMostSeconds = 8'000'000'000;  // (in the year 2223: a time is any number, and has room for so much)

}  // namespace

// ---------------------------------------------------------------------------- the advancements there are

namespace advancement {

static_assert(kNone == table::kNone);

constinit const Tables kOwn = [] {
    Tables t;
    t.count = kCount, t.shown = gen::kShown, t.criteria = kCriteria, t.trees = gen::kRoots;
    t.rows = table::kRows, t.bytes = table::kBytes, t.requirements = table::kRequirements;
    t.tree = table::kTree, t.roots = table::kTrees, t.by_id = table::kById;
    t.advancement_of = table::kAdvancementOf, t.trigger_of = table::kTriggerOf;
    t.name_of = table::kNameOf, t.names = table::kNames;
    t.asks = &criteria::kOwn;
    return t;
}();
constinit thread_local const Tables* t_tables = &kOwn;

std::span<const u8> wire(u32 advancement) {
    const Tables& t = tables();
    return {t.bytes + t.rows[advancement].bytes, t.bytes + t.rows[advancement + 1].bytes};
}

namespace {

std::string_view id(const Tables& t, u32 advancement) {
    const u8* const bytes = t.bytes + t.rows[advancement].bytes;
    u32 n = 0;
    const u32 head = get_varint(bytes, t.bytes + t.rows[advancement + 1].bytes, n);
    return {reinterpret_cast<const char*>(bytes) + head, n};
}

}  // namespace

std::string_view id(u32 advancement) { return id(tables(), advancement); }

u32 find(const Tables& t, const Identifier& wanted) {
    // (As they lie: Identifier.compareTo has the path ahead of the namespace.)
    const auto order = [&](u32 at) {
        const std::string_view its = id(t, t.by_id[at]);
        const usize colon = its.find(':');
        const int path = its.substr(colon + 1).compare(wanted.path);
        return path ? path : its.substr(0, colon).compare(wanted.ns);
    };
    u32 lo = 0, hi = t.count;
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (order(mid) < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < t.count && order(lo) == 0 ? t.by_id[lo] : kNone;
}

u32 find(const Identifier& wanted) { return find(tables(), wanted); }

u32 find(std::string_view name) {
    Identifier wanted;
    return parse_identifier(name, wanted) ? find(wanted) : kNone;
}

u32 parent(u32 advancement) { return tables().rows[advancement].parent; }
bool shown(u32 advancement) { return advancement < tables().shown; }

Range criteria(u32 advancement) { return {tables().rows[advancement].first, tables().rows[advancement].criteria}; }
Reward reward(u32 advancement) {
    const table::Row& row = tables().rows[advancement];
    return {row.experience, tables().packs ? kNone : row.gives};
}
std::string_view criterion_name(u32 criterion) { return tables().names[tables().name_of[criterion]]; }
trigger::Trigger trigger_of(u32 criterion) { return static_cast<trigger::Trigger>(tables().trigger_of[criterion]); }
u32 of(u32 criterion) { return tables().advancement_of[criterion]; }

u32 criterion(u32 advancement, std::string_view name) {
    const Range r = criteria(advancement);
    for (u32 c = r.first; c < r.first + r.count; ++c)
        if (criterion_name(c) == name) return c;
    return kNone;
}

std::span<const u16> all() { return {tables().by_id, tables().count}; }
std::span<const u16> below(u32 advancement) {
    const table::Row& row = tables().rows[advancement];
    return {tables().tree + row.place + 1u, row.below};  // (of one that is in no tree: none)
}

// "ComponentUtils.mergeStyles(title, Style.EMPTY.withColor(color))": what the title says of itself stays.
static bool has_a_colour(std::span<const u8> tag) {
    nbt::Doc doc;
    return doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && doc.root().type == nbt::kCompound &&
           doc.root().get("color");
}

// Advancement.decorateName: "wrapInSquareBrackets(title).withStyle(color)", where the title shows itself in that colour and the
// description on a line below it.
Text name(u32 advancement) {
    if (!shown(advancement)) return Text::literal(id(advancement));
    static constexpr Color kColors[] = {Color::kGreen, Color::kDarkPurple,
                                        Color::kGreen};  // AdvancementType: task, challenge, goal
    const Color color = kColors[tables().rows[advancement].flags & table::kFrame];
    if (const packs::Advancements* const own = tables().packs) {
        const packs::Advancements::Shown& d = own->displays[advancement];
        Text tooltip = Text::encoded(d.title);
        if (!has_a_colour(d.title)) tooltip.color(color);
        tooltip.append("\n").append(Text::encoded(d.description));
        return Text::translatable("chat.square_brackets").arg(Text::encoded(d.title).hover_text(std::move(tooltip))).color(color);
    }
    const table::Display& d = table::kDisplays[advancement];
    Text tooltip = Text::translatable(d.title).color(color).append("\n").append(Text::translatable(d.description));
    return Text::translatable("chat.square_brackets")
        .arg(Text::translatable(d.title).hover_text(std::move(tooltip)))
        .color(color);
}

}  // namespace advancement

// ---------------------------------------------------------------------------- one player's

namespace {

// How many advancements and criteria any tables may have (a number of either is sixteen bits), in words.
constexpr u32 kMostWords = 0x10000 / 64;

}  // namespace

void Advancements::Free::operator()(State* s) const {
    if (s == nobodys()) return;
    s->~State();
    ::operator delete(s, std::align_val_t{alignof(State)});
}

Advancements::State* Advancements::made(const advancement::Tables& of) {
    const u32 criteria = (of.criteria + 63) / 64, all = (of.count + 63) / 64, trees = (of.trees + 63) / 64;
    const u32 words = 2 * criteria + 1 + 3 * all + trees;
    void* const memory =
        ::operator new(sizeof(State) + (usize{words} + of.criteria) * sizeof(u64), std::align_val_t{alignof(State)});
    State* const s = new (memory) State{};
    s->of = &of;
    if (of.packs) s->keeps = of.packs->shared_from_this();
    s->met = criteria, s->done = s->met + criteria + 1, s->visible = s->done + all, s->changed = s->visible + all;
    s->trees = s->changed + all, s->at = words;
    return s;
}

void Advancements::begin() {
    State& s = *state_;
    const advancement::Tables& of = *s.of;
    u64* const open = s.words();
    std::memset(open, 0, usize{s.at} * sizeof(u64));
    std::memset(open, 0xFF, usize{of.criteria / 64} * sizeof(u64));
    if (of.criteria % 64) open[of.criteria / 64] = (1ull << of.criteria % 64) - 1;
    // (How many criteria each trigger has: those of the program are counted while it is built.)
    static constexpr auto count = [](const u8* trigger_of, u32 n, u16(&listening)[trigger::kCount]) {
        for (u32 c = 0; c < n; ++c) ++listening[trigger_of[c]];
    };
    struct Counts {
        u16 of[trigger::kCount] = {};
    };
    static constexpr Counts kOfTheJar = [] {
        Counts c;
        count(table::kTriggerOf, advancement::kCriteria, c.of);
        return c;
    }();
    if (LIKELY(!of.packs)) {
        std::copy_n(kOfTheJar.of, std::size(kOfTheJar.of), s.listening);
    } else {
        std::fill(std::begin(s.listening), std::end(s.listening), u16{0});
        count(of.trigger_of, of.criteria, s.listening);
    }
    s.listens = 0, s.other = ~u64{0};
    for (u32 t = 0; t < trigger::kCount; ++t) s.listens |= u64{s.listening[t] != 0} << t;
    s.tab = advancement::kNone;
    s.buckets = 4;
    s.first_packet = true;
}

Advancements::Advancements() : state_(made(tables())) { begin(); }

// (It says no of every number there may be, whatever the tables are that it is a number in.)
Advancements::State* Advancements::nobodys() {
    struct Nothing {
        State s;
        u64 words[6 * (kMostWords + 1)];
    };
    static_assert(offsetof(Nothing, words) == sizeof(State));
    static const Nothing nothing = [] {
        Nothing n{};
        static constexpr advancement::Tables kNothing;
        n.s.of = &kNothing;
        constexpr u32 kEach = kMostWords + 1;
        n.s.met = kEach, n.s.done = 2 * kEach, n.s.visible = 3 * kEach, n.s.changed = 4 * kEach, n.s.trees = n.s.at = 5 * kEach;
        n.s.tab = advancement::kNone;
        return n;
    }();
    return const_cast<State*>(&nothing.s);  // (who asks is_none() before it writes, writes to none)
}
Advancements Advancements::none() { return Advancements(nobodys()); }

void Advancements::listen(u32 criterion) {
    State& s = *state_;
    const u32 which = s.of->trigger_of[criterion];
    set_bit(s.words(), criterion);
    if (s.listening[which]++ == 0) s.listens |= 1ull << which;
}

void Advancements::unlisten(u32 criterion) {
    State& s = *state_;
    const u32 which = s.of->trigger_of[criterion];
    clear_bit(s.words(), criterion);
    if (--s.listening[which] == 0) s.listens &= ~(1ull << which);
}

// markForVisibilityUpdate: "node = this.tree.get(advancement); if (node != null) this.rootsToUpdate.add(node.root())"
void Advancements::look_at_tree(u32 advancement) {
    if (const u32 root = state_->of->rows[advancement].root; LIKELY(root != advancement::kNone))
        set_bit(state_->words() + state_->trees, root);
}

template <class Do>
void Advancements::each_met(u32 advancement, Do&& todo) const {
    const table::Row& row = state_->of->rows[advancement];
    const u64* const met = state_->words() + state_->met;
    // (A word at a time from its first criterion on, wherever that lies in one.)
    for (u32 done = 0; done < row.criteria; done += 64) {
        const u32 from = row.first + done, at = from & 63;
        const u64* const word = met + (from >> 6);
        const u64 bits = at ? word[0] >> at | word[1] << (64 - at) : word[0];
        each_bit(bits & ~0ull >> (64 - std::min(64u, row.criteria - done)), from, todo);
    }
}

bool Advancements::begun(u32 advancement) const {
    bool any = false;
    if (LIKELY(!is_none())) each_met(advancement, [&](u32) { any = true; });
    return any;
}
bool Advancements::begun() const {
    const u64* const met = state_->words() + state_->met;
    return std::any_of(met, met + criterion_words(), [](u64 word) { return word != 0; });
}

// AdvancementRequirements.test: of each of its lists one is met. (There is a list, and none of them is empty: Advancement.CODEC.)
bool Advancements::complete(u32 advancement) const {
    const advancement::Tables& t = *state_->of;
    const table::Row& row = t.rows[advancement];
    if (UNLIKELY(row.flags & table::kWide)) {
        for (u32 i = row.requirement; i < row.requirement + row.requirements; ++i)
            if (std::none_of(t.members + t.lists[i], t.members + t.lists[i + 1], [&](u16 c) { return met(c); })) return false;
        return true;
    }
    u64 has = 0;
    each_met(advancement, [&](u32 c) { has |= 1ull << (c - row.first); });
    for (u32 i = 0; i < row.requirements; ++i)
        if (!(has & t.requirements[row.requirement + i])) return false;
    return true;
}

// (One that takes itself back with every tick is as a rule none that anybody asks about.)
void Advancements::changes(u32 advancement) {
    const u64* const about = state_->of->asks->asked_about;
    if (UNLIKELY(about != nullptr) && has(about, advancement)) state_->other = ~u64{0};
}

Advancements::Award Advancements::award(u32 criterion, i64 now_ms, u32 nth) {
    if (UNLIKELY(is_none())) return Award::kNothing;  // (of a server without them: whoever asks for one has asked in vain)
    if (met(criterion)) return Award::kNothing;       // AdvancementProgress.grantProgress
    State& s = *state_;
    u64* const words = s.words();
    const u32 a = s.of->advancement_of[criterion];
    set_bit(words + s.met, criterion);
    changes(a);
    // (One that is among those that changed already keeps its place there, which its first has: the last of them says it,
    // `came`.)
    const i64 place = has(words + s.changed, a) ? 0 : std::min(nth, (1u << kWithin) - 1);
    s.times()[criterion] = std::clamp(now_ms, -kMostSeconds * 1000, kMostSeconds * 1000) * (i64{1} << kWithin) + place;
    set_bit(words + s.changed, a);
    if (done(a)) return Award::kMet;  // (by another of its criteria: none of them listens)
    // unregisterListeners: whichever is met - or, of an advancement that is done, any
    if (!complete(a)) {
        unlisten(criterion);
        return Award::kMet;
    }
    set_bit(words + s.done, a);
    const table::Row& row = s.of->rows[a];
    for (u32 c = row.first; c < u32{row.first} + row.criteria; ++c)
        if (listening(c)) unlisten(c);
    look_at_tree(a);
    return Award::kDone;
}

bool Advancements::revoke(u32 criterion) {
    if (!met(criterion)) return false;  // AdvancementProgress.revokeProgress
    State& s = *state_;
    u64* const words = s.words();
    const u32 a = s.of->advancement_of[criterion];
    clear_bit(words + s.met, criterion);
    changes(a);
    set_bit(words + s.changed, a);
    // registerListeners: of one that is done all the same nobody listens; else whoever is not met - of one that was done until
    // now that is not this one alone.
    if (!done(a)) {
        listen(criterion);
        return true;
    }
    if (complete(a)) return true;
    clear_bit(words + s.done, a);
    const table::Row& row = s.of->rows[a];
    for (u32 c = row.first; c < u32{row.first} + row.criteria; ++c)
        if (!met(c)) listen(c);
    look_at_tree(a);
    return true;
}

// Where an advancement stands among those that changed (progressChanged): when it was awarded. One that is not done stands behind
// all of those - nobody sees where: nothing slides in of it.
i64 Advancements::came(u32 advancement) const {
    if (!done(advancement)) return std::numeric_limits<i64>::max();
    i64 last = std::numeric_limits<i64>::min();
    each_met(advancement, [&](u32 c) { last = std::max(last, state_->times()[c]); });
    return last;
}

bool Advancements::news(News& out) {
    out.added.clear(), out.removed.clear(), out.progress.clear(), out.came.clear();
    if (UNLIKELY(is_none())) return false;
    State& s = *state_;
    const advancement::Tables& of = *s.of;
    u64* const words = s.words();
    u64* const changed = words + s.changed;
    u64* const visible = words + s.visible;
    const auto look = [&](u32 t) {  // updateTreeVisibility
        const table::Tree& tree = of.roots[t];
        const u16* const nodes = of.tree + tree.begin;
        evaluate_visibility(
            static_cast<u32>(tree.end - tree.begin),
            [&](u32 i) {
                const u32 above = of.rows[nodes[i]].parent;
                return above == advancement::kNone ? above : static_cast<u32>(of.rows[above].place - tree.begin);
            },
            [&](u32 i) { return nodes[i] < of.shown; }, [&](u32 i) { return (of.rows[nodes[i]].flags & table::kHidden) != 0; },
            [&](u32 i) { return done(nodes[i]); },
            [&](u32 i, bool is) {
                const u16 a = nodes[i];
                if (is == has(visible, a)) return;
                if (!is) {
                    clear_bit(visible, a);
                    out.removed.push_back(a);
                    return;
                }
                set_bit(visible, a);
                out.added.push_back(a);
                set_bit(changed, a);  // ("if (this.progress.containsKey(advancement))": every one is in there from the start)
            });
    };
    for (u32 w = s.trees; w < s.at; ++w) each_bit(std::exchange(words[w], 0), (w - s.trees) * 64, look);
    usize n = 0;
    for (u32 w = 0; w < advancement_words(); ++w) {
        each_bit(changed[w] & visible[w], w * 64, [&](u32 a) { out.came.emplace_back(came(a), static_cast<u16>(a)); });
        n += static_cast<usize>(std::popcount(changed[w]));
        changed[w] = 0;
    }
    s.buckets = buckets_for(n, s.buckets);
    // Whoever has nothing yet is sent nothing, and that was its first packet all the same.
    out.reset = s.first_packet;
    s.first_packet = false;
    if (out.added.empty() && out.removed.empty() && out.came.empty()) return false;
    in_the_order_of_a_set(of, out.added);
    in_the_order_of_a_set(of, out.removed);
    // progressChanged is gone through, and what is visible of it put into the packet's map.
    std::sort(out.came.begin(), out.came.end());
    for (const auto& [when, a] : out.came) out.progress.push_back(a);
    in_the_order_of_a_set(of, out.progress, s.buckets);
    in_the_order_of_a_set(of, out.progress);
    return true;
}

bool Advancements::select_tab(u32 advancement) {
    if (UNLIKELY(is_none())) return false;
    State& s = *state_;
    const u16 was = s.tab;
    // (One whose parent is not there is no root, and in no tree.)
    const bool root = advancement != advancement::kNone && s.of->rows[advancement].parent == advancement::kNone &&
                      s.of->rows[advancement].root != advancement::kNone;
    s.tab = static_cast<u16>(root && advancement < s.of->shown ? advancement : advancement::kNone);
    return s.tab != was;
}

// ---------------------------------------------------------------------------- update_advancements

usize UpdateAdvancements::bound() const {
    usize n = 2 + 3 * kVarIntMaxBytes;
    for (const u16 a : news.added) n += advancement::wire(a).size();
    for (const u16 a : news.removed) n += str_bound(advancement::id(a));
    for (const u16 a : news.progress) {
        n += str_bound(advancement::id(a)) + kVarIntMaxBytes;
        const advancement::Range r = advancement::criteria(a);
        for (u32 c = r.first; c < r.first + r.count; ++c) n += str_bound(advancement::criterion_name(c)) + 1 + 8;
    }
    return n;
}

u8* UpdateAdvancements::encode(u8* p) const {
    p = put_varint(put_bool(p, news.reset), static_cast<u32>(news.added.size()));
    for (const u16 a : news.added) {
        const std::span<const u8> bytes = advancement::wire(a);
        p = put_bytes(p, bytes.data(), bytes.size());
    }
    p = put_varint(p, static_cast<u32>(news.removed.size()));
    for (const u16 a : news.removed) p = put_str(p, advancement::id(a));
    p = put_varint(p, static_cast<u32>(news.progress.size()));
    for (const u16 a : news.progress) {  // AdvancementProgress.STREAM_CODEC: every criterion of it, and when it was met if it was
        const advancement::Range r = advancement::criteria(a);
        p = put_varint(put_str(p, advancement::id(a)), r.count);
        for (u32 c = r.first; c < r.first + r.count; ++c) {
            p = put_bool(put_str(p, advancement::criterion_name(c)), of.met(c));
            if (of.met(c)) p = put_be64(p, static_cast<u64>(of.met_at(c)));
        }
    }
    return put_bool(p, show);
}

void AdvancementFrame::write(base::ByteBuf& out, i32 threshold, const UpdateAdvancements& packet) {
    const base::ByteBuf& had = bodies_[last_];
    base::ByteBuf& body = bodies_[last_ ^ 1];
    body.clear();
    u8* const p = body.reserve(kVarIntMaxBytes + packet.bound());
    body.commit(packet.encode(put_varint(p, UpdateAdvancements::kId)));
    if (threshold != threshold_ || body.len != had.len || std::memcmp(body.data, had.data, body.len) != 0) {
        last_ ^= 1;
        threshold_ = threshold;
        ++framed;
        frame_.clear();
        // (All there is of the jar's comes to 463 KB. A pack's are held to what a client takes at once when they are read -
        // kMostToTell -, but not to what is left of them behind the compression.)
        if (UNLIKELY(!frame_raw(frame_, threshold, {body.data, body.len}))) {
            frame_.clear();
            LOG_WARN("%u bytes of advancements are more than a client takes in one packet: they are not told", body.len);
        }
    }
    out.append(frame_.data, frame_.len);
}

void AdvancementFrame::forget_a_long_one() {
    if (LIKELY(bodies_[0].cap <= kKept && bodies_[1].cap <= kKept && frame_.cap <= kKept)) return;
    bodies_[0].reset(), bodies_[1].reset(), frame_.reset();
}

// ---------------------------------------------------------------------------- as a player's file keeps it
//
// A version, how many criteria are met, and each: what it is known by (gen_advancements._key: a number made of both its names,
// which stays what it is when a later version of the game puts advancements in between - the numbers of all of them go by their
// ids) and when it was met, in seconds: vanilla's file says it as "yyyy-MM-dd HH:mm:ss Z", and whoever comes back is told whole
// seconds.
//
// That number tells the jar's from one another and nobody else's: what is of a data pack is kept by its names (version 2). Behind
// what version 1 has, how many advancements there are of which something so named is met, and each: its id, how many of its
// criteria, and each of these: its name, and when. A file in which there is none of those is of version 1. One of the jar's that
// a pack has put another in the place of is known by its names as well, if both are the jar's: so it is the same in a world that
// has the pack no more.

namespace {

constexpr u8 kVersion = 1, kVersionNamed = 2;
constexpr u32 kCriterionBytes = 4 + 8;

i64 seconds_of(i64 ms) { return std::chrono::floor<std::chrono::seconds>(std::chrono::milliseconds(ms)).count(); }

}  // namespace

void Advancements::save(base::ByteBuf& out) const {
    if (UNLIKELY(is_none())) return;
    const advancement::Tables& t = *state_->of;
    const packs::Advancements* const own = t.packs;
    const u64* const met = state_->words() + state_->met;
    const auto jars = [&](u32 c) { return LIKELY(!own) ? c : u32{own->jar_of[c]}; };
    u32 n = 0;
    std::vector<u32> named;  // by criterion: those that are not the jar's
    for (u32 w = 0; w < criterion_words(); ++w)
        each_bit(met[w], w * 64, [&](u32 c) { jars(c) != advancement::kNone ? void(++n) : named.push_back(c); });
    if (n == 0 && named.empty())
        return;  // ("if (progress.hasProgress())": of none there is nothing to be said, as of a new player)
    u8* p = put_be32(put_u8(out.reserve(1 + 4 + usize{n} * kCriterionBytes), named.empty() ? kVersion : kVersionNamed), n);
    for (u32 w = 0; w < criterion_words(); ++w)
        each_bit(met[w], w * 64, [&](u32 c) {
            if (const u32 jar = jars(c); jar != advancement::kNone)
                p = put_be64(put_be32(p, table::kKeyOf[jar]), static_cast<u64>(seconds_of(met_at(c))));
        });
    out.commit(p);
    if (LIKELY(named.empty())) return;
    // (An advancement's criteria stand one behind the other.)
    const auto of_the_same = [&](usize i) {
        usize end = i + 1;
        while (end < named.size() && t.advancement_of[named[end]] == t.advancement_of[named[i]]) ++end;
        return end;
    };
    const auto id_of = [&](u32 a) {
        const u8* const bytes = t.bytes + t.rows[a].bytes;
        u32 size = 0;
        const u32 head = get_varint(bytes, t.bytes + t.rows[a + 1].bytes, size);
        return std::string_view(reinterpret_cast<const char*>(bytes) + head, size);
    };
    u32 advancements = 0;
    for (usize i = 0; i < named.size(); i = of_the_same(i)) ++advancements;
    out.commit(put_varint(out.reserve(kVarIntMaxBytes), advancements));
    for (usize i = 0; i < named.size();) {
        const usize end = of_the_same(i);
        const std::string_view id = id_of(t.advancement_of[named[i]]);
        out.commit(put_varint(put_str(out.reserve(str_bound(id) + kVarIntMaxBytes), id), static_cast<u32>(end - i)));
        for (; i < end; ++i) {
            const std::string_view name = t.names[t.name_of[named[i]]];
            out.commit(put_be64(put_str(out.reserve(str_bound(name) + 8), name), static_cast<u64>(seconds_of(met_at(named[i])))));
        }
    }
}

bool Advancements::load(std::span<const u8> bytes) {
    if (UNLIKELY(is_none())) return false;
    begin();
    const packs::Advancements* const own = state_->of->packs;
    Reader r(bytes);
    const u8 version = r.u8v();
    const u32 n = r.be32();
    if (!r.ok || (version != kVersion && version != kVersionNamed) || r.remaining() < u64{n} * kCriterionBytes ||
        (version == kVersion && r.remaining() != u64{n} * kCriterionBytes))
        return false;
    u32 gone = 0;
    const auto is_met = [&](u32 criterion, i64 seconds) {
        if (criterion == advancement::kNone) return void(++gone);
        // applyFrom: what it says is there, is to be told, and its tree looked at - done or not
        award(criterion, std::clamp(seconds, -kMostSeconds, kMostSeconds) * 1000);
        look_at_tree(state_->of->advancement_of[criterion]);
    };
    for (u32 i = 0; i < n; ++i) {
        const u32 key = r.be32();
        const i64 seconds = static_cast<i64>(r.be64());
        const u16* const at = std::lower_bound(std::begin(table::kByKey), std::end(table::kByKey), key,
                                               [](u16 c, u32 wanted) { return table::kKeyOf[c] < wanted; });
        const bool known = at != std::end(table::kByKey) && table::kKeyOf[*at] == key;
        is_met(!known ? u32{advancement::kNone} : LIKELY(!own) ? u32{*at} : u32{own->of_jar[*at]}, seconds);
    }
    if (version == kVersionNamed) {
        const u32 advancements = r.varint();
        for (u32 i = 0; i < advancements && r.ok; ++i) {
            const u32 a = advancement::find(r.str(advancement::kMostOfAName));
            const u32 criteria = r.varint();
            for (u32 k = 0; k < criteria && r.ok; ++k) {
                const std::string_view name = r.str(advancement::kMostOfAName);
                const i64 seconds = static_cast<i64>(r.be64());
                if (r.ok) is_met(a == advancement::kNone ? a : advancement::criterion(a, name), seconds);
            }
        }
        if (!r.ok || r.remaining() != 0) return false;
    }
    // "Ignored advancement '{}' in progress file {} - it doesn't exist anymore?"
    if (gone) LOG_WARN("%u criteria that a player had met are no longer any: they are left out", gone);
    return true;
}

bool Advancements::renumber() {
    if (is_none() || state_->of == &tables()) return false;
    base::ByteBuf kept;
    save(kept);
    const bool was_noted = noted;
    state_.reset(made(tables()));
    noted = was_noted;
    if (kept.len == 0 || !load({kept.data, kept.len})) begin();
    return true;
}

// ---------------------------------------------------------------------------- in the game

// Something of its advancements is another than it was: its client hears of it in the player's next tick.
void Game::note_advancements(u32 pi) {
    bool& noted = players_[pi].records.advancements.noted;
    if (noted) return;
    noted = true;
    advancements_changed_.push_back(ents_.handle(pi));
}

// PlayerList.getPlayerAdvancements, of who joins: from here on its criteria are asked for (registerListeners), and what it brings
// with it is told in its first tick.
void Game::begin_advancements(u32 pi) {
    if (UNLIKELY(!has_.advancements)) return;  // (nothing listens, and never will: send_no_advancements)
    players_[pi].listens = players_[pi].records.advancements.listens();
    note_advancements(pi);
}

// Of a server without them (the option players.advancements) a client is told that once: a first packet with nothing in it, which
// takes away whatever another server behind the same proxy has told it.
void Game::send_no_advancements(u32 pi) {
    Advancements::News nothing;
    nothing.reset = true;
    send(pi, UpdateAdvancements{nothing, players_[pi].records.advancements, false});
}

// PlayerAdvancements.award. What is given for an advancement may award again - a recipe that is new to a player is something that
// happens to it (`recipe_unlocked`) -: by then all of this one is written, and it listens no more.
bool Game::award_criterion(u32 pi, u32 criterion) {
    Player& p = players_[pi];
    if (awards_++ == 0) awards_ms_ = base::unix_ms();
    const Advancements::Award got = p.records.advancements.award(criterion, awards_ms_, awards_);
    if (got == Advancements::Award::kNothing) return false;
    p.listens = p.records.advancements.listens();
    note_advancements(pi);
    if (got == Advancements::Award::kDone) reward_advancement(pi, advancement::of(criterion));
    return true;
}

// AdvancementRewards.grant, and what PlayerAdvancements.award says behind it.
//
// In a run a function is but queued there ("functions.execute", ExecutionContext), so what a command brought about is announced
// ahead of what the command answers; outside of one it has been run by then, and speaks first. Whoever is announced behind
// others that wait waits as well.
void Game::reward_advancement(u32 pi, u32 advancement) {
    const advancement::Reward reward = advancement::reward(advancement);
    give_experience_points(pi, reward.experience);
    const packs::Advancements* const own = tables().packs;
    if (LIKELY(own == nullptr)) {
        if (reward.recipe != advancement::kNone) {
            const RecipeNumber recipe = recipe_of_the_jar(reward.recipe);  // (kNoRecipe is none to award: byKey(...).ifPresent)
            award_recipes(pi, {&recipe, 1});
        }
        return announce_advancement(pi, advancement);
    }
    const u16 gives = tables().rows[advancement].gives;
    const packs::Advancements::Gift* const gift = gives == advancement::kNone ? nullptr : &own->gifts[gives];
    // (A recipe may award again, and that give the next: ten thousand calls inside one another, if a pack has it so.)
    const bool at_once = !gift || (gift->loot.empty() && gift->function.empty() && recipes_depth_ < kDeepestReward);
    const bool announces = !rewards_follow_ && (run_->running || run_->begun);
    if (at_once && (announces || !owes_rewards())) {
        ++recipes_depth_;
        if (gift) award_recipes_of(pi, gift->recipes);
        --recipes_depth_;
        return announce_advancement(pi, advancement);
    }
    if (announces) announce_advancement(pi, advancement);
    rewards_owed_.push_back({ents_.handle(pi), static_cast<u16>(advancement), announces});
}

// ServerPlayer.awardRecipesByKey: "this.server.getRecipeManager().byKey(id).ifPresent(...)"
void Game::award_recipes_of(u32 pi, std::span<const std::string> ids) {
    if (ids.empty()) return;
    std::vector<RecipeNumber> recipes;
    for (const std::string& id : ids)
        if (const RecipeNumber recipe = find_recipe(id); recipe != kNoRecipe) recipes.push_back(recipe);
    award_recipes(pi, recipes);
}

// "if (display.announceToChat() && getGameRules().get(SHOW_ADVANCEMENT_MESSAGES)) playerList.broadcastSystemMessage(
// display.type().createAnnouncement(...), false)".
void Game::announce_advancement(u32 pi, u32 advancement) {
    const u32 flags = tables().rows[advancement].flags;
    if (!(flags & table::kAnnounced) || !show_advancement_messages_) return;
    static constexpr std::string_view kAnnouncements[] = {"chat.type.advancement.task", "chat.type.advancement.challenge",
                                                          "chat.type.advancement.goal"};
    broadcast_system(
        Text::translatable(kAnnouncements[flags & table::kFrame]).arg(display_name(pi)).arg(advancement::name(advancement)));
}

// "for (lootTable : this.loot) for (itemStack : lootTable.getRandomItems(params)) ..."; "player.awardRecipesByKey(this.recipes)";
// "server.getFunctions().execute(function, player.createCommandSourceStack().withSuppressedOutput().withPermission(
// LevelBasedPermissionSet.GAMEMASTER))".
void Game::give_reward(u32 pi, u32 advancement) {
    // (What a function brings about may be another library. This one is held until it is done.)
    const std::shared_ptr<const packs::Library> library = library_;
    const u16 gives = tables().rows[advancement].gives;
    if (gives == advancement::kNone) return;
    const packs::Advancements::Gift& gift = tables().packs->gifts[gives];
    const entity::Handle who = ents_.handle(pi);
    rewards_left_ -= kTableCosts * static_cast<i64>(gift.loot.size());
    std::vector<ItemStack> made;
    for (const LootTable& named : gift.loot) {
        const LootTable& table = named.name.empty() ? named : drawn_loot_table(library.get(), named.name);
        loot::Params given;
        given.at(ents_.x[pi], ents_.y[pi], ents_.z[pi]).self = pi;
        Tables::roll(*this, table, LootDraws::kSequence, given, 0, made);
    }
    bool changes = false;
    for (ItemStack& stack : made) {
        Player& p = players_[pi];
        // "if (player.addItem(itemStack)) { level.playSound(null, ..., SoundEvents.ITEM_PICKUP, SoundSource.PLAYERS, 0.2F,
        // ((nextFloat() - nextFloat()) * 0.7F + 1.0F) * 2.0F); changes = true; } else { drop = player.drop(itemStack, false); ...
        // drop.setNoPickUpDelay(); drop.setTarget(player.getUUID()); }"
        dirty_[pi] |= kMenuDirty | kEquipDirty;
        // (A stack of a size that nobody may be made to carry lies before it: may_carry.)
        if (!may_carry(p, stack) || !p.menu.inv.add(-1, stack, p.instabuild())) {
            drop_at_feet(pi, std::move(stack));
            continue;
        }
        play_sound(gen::sound::kEntityItemPickup, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 0.2f,
                   ((random_float() - random_float()) * 0.7f + 1.0f) * 2.0f);
        changes = true;
    }
    // What a stack or a recipe awards is granted in the middle of this one, and all its function does is done, ahead of what
    // this one gives next. False: the player is not here any more.
    const auto follows = [&](auto&& awards) {
        const bool before = std::exchange(rewards_follow_, true);
        awards();
        rewards_follow_ = before;
        if (owes_rewards()) give_owed_rewards();
        pi = ents_.resolve(who);
        return pi < players_.size();
    };
    if (changes && !follows([&] { tell_menu(pi); })) return;  // "player.containerMenu.broadcastChanges()"
    if (!gift.recipes.empty() && !follows([&] { award_recipes_of(pi, gift.recipes); })) return;
    if (gift.function.empty()) return;
    cmd::Source source = source_of(pi);
    source.silent = true, source.level = cmd::kGamemasters;
    const u64 before = run_->commands;
    run_functions(std::span<const std::string>(&gift.function, 1), source);
    rewards_left_ -= static_cast<i64>(run_->commands - before);
}

// Each in its order, with all that comes of it: what a function's commands award is given behind the command it happened in
// (Run::command), by a call of this one inside of this one, which looks at no more than has come since.
void Game::give_owed_rewards() {
    if (UNLIKELY(rewards_depth_ == kDeepestReward)) return;  // (whoever is further out has them behind what it is at)
    const bool in_a_run = run_->running || run_->begun;
    const usize first = rewards_first_, own = rewards_owed_.size();
    const bool outermost = rewards_depth_++ == 0;
    for (usize i = first; i < rewards_owed_.size(); ++i) {
        const RewardOwed owed = rewards_owed_[i];
        const bool call = UNLIKELY(owed.call != kNone);  // (what an enchantment runs is its place's: of whoever is gone, too)
        const u32 pi = ents_.resolve(owed.who);
        if (!call && pi >= players_.size()) continue;  // (it has left)
        if (outermost && !in_a_run && i < own && !rewards_waited_) rewards_left_ = std::max(1, max_command_sequence_length_);
        if (UNLIKELY(!in_a_run && rewards_left_ <= 0)) {
            if (call)
                Enchants::too_much(*this);  // (it comes again with the next hit, or not at all)
            else
                put_off_reward(owed);
            continue;
        }
        --rewards_left_;
        rewards_first_ = rewards_owed_.size();
        if (call) {
            Enchants::run_call(*this, owed.call);
            rewards_first_ = first;
            continue;
        }
        give_reward(pi, owed.advancement);
        if (const u32 now = ents_.resolve(owed.who); now < players_.size() && !owed.announced)
            announce_advancement(now, owed.advancement);
        rewards_first_ = first;
    }
    rewards_owed_.resize(first);
    --rewards_depth_;
    if (UNLIKELY(enchants_ != nullptr) && first == 0 && rewards_depth_ == 0) enchants_->calls.clear();
}

// (In the game of whoever has them: by its numbers.)
void Game::put_off_reward(const RewardOwed& owed) {
    if (tick_ms_ >= late_said_ms_) {
        late_said_ms_ = tick_ms_ + 60'000;
        LOG_WARN(
            "What advancements give awards others, and so on: more than max_command_sequence_length (%d) allows in one tick. "
            "%s and what is behind it %s",
            max_command_sequence_length_, std::string(advancement::id(owed.advancement)).c_str(),
            rewards_late_.size() < kMostLateRewards ? "wait for the next" : "are not given: too many wait");
    }
    if (rewards_late_.size() < kMostLateRewards) rewards_late_.push_back(owed);
}
void Game::give_late_rewards() {
    // (What is owed besides has come since, and is behind these: its place is ahead of rewards_first_ for as long.)
    const std::vector<RewardOwed> late = std::exchange(rewards_late_, {});
    const usize first = std::exchange(rewards_first_, rewards_owed_.size());
    rewards_owed_.insert(rewards_owed_.end(), late.begin(), late.end());
    rewards_left_ = std::max(1, max_command_sequence_length_);
    rewards_waited_ = true;
    give_owed_rewards();
    rewards_waited_ = false;
    rewards_first_ = first;
}
void Game::take_late_rewards(u32 pi, std::vector<RewardOwed>& out) {
    const entity::Handle who = ents_.handle(pi);
    std::erase_if(rewards_late_, [&](const RewardOwed& r) { return r.who == who && (out.push_back(r), true); });
}

namespace {

// The number an advancement of other tables has in this thread's; kNone: it is none of these.
u32 number_now(const advancement::Tables& was, u32 advancement) {
    const advancement::Tables* const now = std::exchange(advancement::t_tables, &was);
    const std::string id(advancement::id(advancement));
    advancement::t_tables = now;
    return advancement::find(id);
}

}  // namespace

// (Ahead of what makes its progress one of this game's tables: these are of the same as that.)
void Game::bring_late_rewards(u32 pi, std::span<const RewardOwed> brought) {
    const advancement::Tables& was = players_[pi].records.advancements.of();
    for (const RewardOwed& r : brought)
        if (const u32 a = number_now(was, r.advancement); a != advancement::kNone)
            rewards_late_.push_back({ents_.handle(pi), static_cast<u16>(a), r.announced});
}

void Game::renumber_advancements(const advancement::Tables& was) {
    enters_any_block_ = Criteria::enters_any_block();
    unanswered_said_ = false;
    // (What waits for this loop's tick; and what is owed yet of what came ahead of the library.)
    for (std::vector<RewardOwed>* const all : {&rewards_late_, &rewards_owed_})
        std::erase_if(*all, [&](RewardOwed& r) {
            if (r.call != kNone) return false;  // (it has its function by a number that no reload changes)
            const u32 a = number_now(was, r.advancement);
            r.advancement = static_cast<u16>(a);
            return a == advancement::kNone;
        });
    if (UNLIKELY(!has_.advancements)) return;
    for (Player& p : players_)
        if (p.records.advancements.renumber()) p.listens = p.records.advancements.listens();
}

// PlayerAdvancements.revoke
bool Game::revoke_criterion(u32 pi, u32 criterion) {
    Player& p = players_[pi];
    if (!p.records.advancements.revoke(criterion)) return false;
    p.listens = p.records.advancements.listens();
    note_advancements(pi);
    return true;
}

// PlayerAdvancements.flushDirty
void Game::flush_advancements(u32 pi, bool show) {
    static thread_local Advancements::News news;  // (kept: as a rule there is one advancement in it)
    Player& p = players_[pi];
    Advancements& mine = p.records.advancements;
    if (mine.news(news)) advancement_frame_.write(out(pi), p.threshold, UpdateAdvancements{news, mine, show});
}

// ServerPlayer.tick: "this.updatePlayerAttributes(); this.advancements.flushDirty(this, true)" - here, of whom anything changed.
// Who is dead and out of the level has no ticks until it is back, and hears of it then; who is on its way to another dimension,
// there (unpack_traveller). And who is to be told all there is, for a `/reload` has changed it, waits for its turn: that is a
// millisecond each, and a pack that awards something with every tick would have everybody told at once (Packs::tell_some).
void Game::tell_advancements() {
    usize wait = 0;
    for (const entity::Handle who : advancements_changed_) {
        const u32 pi = ents_.resolve(who);
        if (pi >= players_.size()) continue;  // (it has left)
        const bool turn = LIKELY(players_[pi].packs_told.advancements == library_->parts.advancements);
        if ((ents_.flags[pi] & entity::flag::kGone) || (dirty_[pi] & kLeaving) || !turn) {
            advancements_changed_[wait++] = who;
            continue;
        }
        players_[pi].records.advancements.noted = false;
        flush_advancements(pi, true);
    }
    advancements_changed_.resize(wait);
    advancement_frame_.forget_a_long_one();
}

// ServerGamePacketListenerImpl.handleSeenAdvancements, PlayerAdvancements.setSelectedTab: a client that turns to the tree of a
// root is told that it is that one; of anything else that there is, that it is none.
void Game::on_seen_advancements(u32 pi, const sb::SeenAdvancements& seen) {
    if (seen.action != sb::SeenAdvancements::kOpenedTab) return;
    const u32 wanted = advancement::find(seen.tab);
    Advancements& mine = players_[pi].records.advancements;
    if (wanted == advancement::kNone || !mine.select_tab(wanted)) return;
    send(pi, cb::SelectAdvancementsTab{mine.tab() == advancement::kNone ? std::string_view() : advancement::id(mine.tab())});
}

}  // namespace server
