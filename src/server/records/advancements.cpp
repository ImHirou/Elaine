// SPDX-License-Identifier: GPL-3.0-or-later
// Advancements (docs/conventions/records.md, "Advancements").
#include "server/records/advancements.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>
#include <limits>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "proto/wire.hpp"
#include "server/game.hpp"
#include "text/text.hpp"

#include PROTO_GEN_ADVANCEMENT_TABLES_HPP

namespace server {

using namespace proto;
using text::Color;
using text::Text;

namespace {

namespace table = proto::gen::advancements;
using table::kRows;

constexpr std::string_view kNamespace = "minecraft:";  // (of every one of them: they are the vanilla pack's)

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
void in_the_order_of_a_set(std::vector<u16>& all, u8 buckets) {
    if (all.size() < 2) return;
    const u32 mask = (1u << buckets) - 1;
    std::stable_sort(all.begin(), all.end(), [mask](u16 a, u16 b) { return (kRows[a].hash & mask) < (kRows[b].hash & mask); });
}
void in_the_order_of_a_set(std::vector<u16>& all) { in_the_order_of_a_set(all, buckets_for(all.size())); }

constexpr i64 kMostSeconds = 8'000'000'000;  // (in the year 2223: a time is any number, and has room for so much)

}  // namespace

// ---------------------------------------------------------------------------- the advancements there are

namespace advancement {

static_assert(kNone == table::kNone);

std::span<const u8> wire(u32 advancement) {
    return {table::kBytes + kRows[advancement].bytes, table::kBytes + kRows[advancement + 1].bytes};
}

std::string_view id(u32 advancement) {
    const std::span<const u8> bytes = wire(advancement);
    u32 n = 0;
    const u32 head = get_varint(bytes.data(), bytes.data() + bytes.size(), n);
    return {reinterpret_cast<const char*>(bytes.data()) + head, n};
}

u32 find(const Identifier& wanted) {
    if (wanted.ns.size() + 1 != kNamespace.size() || !kNamespace.starts_with(wanted.ns)) return kNone;
    const auto path = [](u32 at) { return id(table::kById[at]).substr(kNamespace.size()); };
    u32 lo = 0, hi = kCount;
    while (lo < hi) {
        const u32 mid = (lo + hi) / 2;
        if (path(mid) < wanted.path)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < kCount && path(lo) == wanted.path ? table::kById[lo] : kNone;
}

u32 find(std::string_view name) {
    Identifier wanted;
    return parse_identifier(name, wanted) ? find(wanted) : kNone;
}

u32 parent(u32 advancement) { return kRows[advancement].parent; }
bool shown(u32 advancement) { return advancement < gen::kShown; }

Range criteria(u32 advancement) { return {kRows[advancement].first, kRows[advancement].criteria}; }
Reward reward(u32 advancement) { return {kRows[advancement].experience, kRows[advancement].recipe}; }
std::string_view criterion_name(u32 criterion) { return table::kNames[table::kNameOf[criterion]]; }
trigger::Trigger trigger_of(u32 criterion) { return static_cast<trigger::Trigger>(table::kTriggerOf[criterion]); }
u32 of(u32 criterion) { return table::kAdvancementOf[criterion]; }

u32 criterion(u32 advancement, std::string_view name) {
    const Range r = criteria(advancement);
    for (u32 c = r.first; c < r.first + r.count; ++c)
        if (criterion_name(c) == name) return c;
    return kNone;
}

std::span<const u16> all() { return table::kById; }
std::span<const u16> below(u32 advancement) {
    return std::span(table::kTree).subspan(kRows[advancement].place + 1u, kRows[advancement].below);
}

// Advancement.decorateName: "wrapInSquareBrackets(title).withStyle(color)", where the title shows itself in that colour and the
// description on a line below it.
Text name(u32 advancement) {
    if (!shown(advancement)) return Text::literal(id(advancement));
    static constexpr Color kColors[] = {Color::kGreen, Color::kDarkPurple,
                                        Color::kGreen};  // AdvancementType: task, challenge, goal
    const table::Display& d = table::kDisplays[advancement];
    const Color color = kColors[kRows[advancement].flags & table::kFrame];
    Text tooltip = Text::translatable(d.title).color(color).append("\n").append(Text::translatable(d.description));
    return Text::translatable("chat.square_brackets")
        .arg(Text::translatable(d.title).hover_text(std::move(tooltip)))
        .color(color);
}

}  // namespace advancement

// ---------------------------------------------------------------------------- one player's

const Advancements::Now& Advancements::fresh() {
    static constexpr Now kFresh = [] {
        Now n{};
        for (u32 c = 0; c < advancement::kCriteria; ++c) {
            n.open[c >> 6] |= 1ull << (c & 63);
            ++n.listening[table::kTriggerOf[c]];
            n.listens |= 1ull << table::kTriggerOf[c];
        }
        n.tab = advancement::kNone;
        n.buckets = 4;
        n.first_packet = true;
        return n;
    }();
    return kFresh;
}

Advancements::Advancements() : state_(new State) { state_->now = fresh(); }  // (the times are left as they are)

Advancements::State* Advancements::nobodys() {
    static const State nothing = [] {
        State s{};
        s.now.tab = advancement::kNone;
        return s;
    }();
    return const_cast<State*>(&nothing);  // (who asks is_none() before it writes, writes to none)
}
Advancements Advancements::none() { return Advancements(nobodys()); }

void Advancements::listen(u32 criterion) {
    Now& s = state_->now;
    const u32 which = table::kTriggerOf[criterion];
    set_bit(s.open, criterion);
    if (s.listening[which]++ == 0) s.listens |= 1ull << which;
}

void Advancements::unlisten(u32 criterion) {
    Now& s = state_->now;
    const u32 which = table::kTriggerOf[criterion];
    clear_bit(s.open, criterion);
    if (--s.listening[which] == 0) s.listens &= ~(1ull << which);
}

u64 Advancements::met_of(u32 advancement) const {
    const table::Row& row = kRows[advancement];
    const u64* const from = state_->now.met + (row.first >> 6);
    const u32 at = row.first & 63;
    const u64 met = at ? from[0] >> at | from[1] << (64 - at) : from[0];
    return met & ~0ull >> (64 - row.criteria);  // (it has one at the least and sixty-four at the most: gen_advancements.py)
}

bool Advancements::begun() const {
    return std::any_of(std::begin(state_->now.met), std::end(state_->now.met), [](u64 word) { return word != 0; });
}

// AdvancementRequirements.test: of each of its lists one is met. (There is a list: gen_advancements.py.)
bool Advancements::complete(u32 advancement) const {
    const table::Row& row = kRows[advancement];
    const u64 met = met_of(advancement);
    for (u32 i = 0; i < row.requirements; ++i)
        if (!(met & table::kRequirements[row.requirement + i])) return false;
    return true;
}

Advancements::Award Advancements::award(u32 criterion, i64 now_ms, u32 nth) {
    if (UNLIKELY(is_none())) return Award::kNothing;  // (of a server without them: whoever asks for one has asked in vain)
    Now& s = state_->now;
    if (has(s.met, criterion)) return Award::kNothing;  // AdvancementProgress.grantProgress
    const u32 a = table::kAdvancementOf[criterion];
    set_bit(s.met, criterion);
    // (One that is among those that changed already keeps its place there, which its first has: the last of them says it,
    // `came`.)
    const i64 place = has(s.changed, a) ? 0 : std::min(nth, (1u << kWithin) - 1);
    state_->met_at[criterion] = std::clamp(now_ms, -kMostSeconds * 1000, kMostSeconds * 1000) * (i64{1} << kWithin) + place;
    set_bit(s.changed, a);
    if (has(s.done, a)) return Award::kMet;  // (by another of its criteria: none of them listens)
    // unregisterListeners: whichever is met - or, of an advancement that is done, any
    if (!complete(a)) {
        unlisten(criterion);
        return Award::kMet;
    }
    set_bit(s.done, a);
    const table::Row& row = kRows[a];
    for (u32 c = row.first; c < u32{row.first} + row.criteria; ++c)
        if (has(s.open, c)) unlisten(c);
    s.trees |= static_cast<u8>(1u << row.root);  // markForVisibilityUpdate
    return Award::kDone;
}

bool Advancements::revoke(u32 criterion) {
    Now& s = state_->now;
    if (!has(s.met, criterion)) return false;  // AdvancementProgress.revokeProgress
    const u32 a = table::kAdvancementOf[criterion];
    clear_bit(s.met, criterion);
    set_bit(s.changed, a);
    // registerListeners: of one that is done all the same nobody listens; else whoever is not met - of one that was done until
    // now that is not this one alone.
    if (!has(s.done, a)) {
        listen(criterion);
        return true;
    }
    if (complete(a)) return true;
    clear_bit(s.done, a);
    const table::Row& row = kRows[a];
    for (u32 c = row.first; c < u32{row.first} + row.criteria; ++c)
        if (!has(s.met, c)) listen(c);
    s.trees |= static_cast<u8>(1u << row.root);
    return true;
}

// Where an advancement stands among those that changed (progressChanged): when it was awarded. One that is not done stands behind
// all of those - nobody sees where: nothing slides in of it.
i64 Advancements::came(u32 advancement) const {
    if (!done(advancement)) return std::numeric_limits<i64>::max();
    i64 last = std::numeric_limits<i64>::min();
    each_bit(met_of(advancement), kRows[advancement].first, [&](u32 c) { last = std::max(last, state_->met_at[c]); });
    return last;
}

bool Advancements::news(News& out) {
    out.added.clear(), out.removed.clear(), out.progress.clear(), out.came.clear();
    if (UNLIKELY(is_none())) return false;
    Now& s = state_->now;
    each_bit(s.trees, 0, [&](u32 t) {  // updateTreeVisibility
        const table::Tree& tree = table::kTrees[t];
        const u16* const nodes = table::kTree + tree.begin;
        evaluate_visibility(
            static_cast<u32>(tree.end - tree.begin),
            [&](u32 i) {
                const u32 above = kRows[nodes[i]].parent;
                return above == advancement::kNone ? above : static_cast<u32>(kRows[above].place - tree.begin);
            },
            [&](u32 i) { return advancement::shown(nodes[i]); },
            [&](u32 i) { return (kRows[nodes[i]].flags & table::kHidden) != 0; }, [&](u32 i) { return has(s.done, nodes[i]); },
            [&](u32 i, bool visible) {
                const u16 a = nodes[i];
                if (visible == has(s.visible, a)) return;
                if (!visible) {
                    clear_bit(s.visible, a);
                    out.removed.push_back(a);
                    return;
                }
                set_bit(s.visible, a);
                out.added.push_back(a);
                set_bit(s.changed, a);  // ("if (this.progress.containsKey(advancement))": every one is in there from the start)
            });
    });
    s.trees = 0;
    usize changed = 0;
    for (u32 w = 0; w < kWords; ++w) {
        each_bit(s.changed[w] & s.visible[w], w * 64, [&](u32 a) { out.came.emplace_back(came(a), static_cast<u16>(a)); });
        changed += static_cast<usize>(std::popcount(s.changed[w]));
        s.changed[w] = 0;
    }
    s.buckets = buckets_for(changed, s.buckets);
    // Whoever has nothing yet is sent nothing, and that was its first packet all the same.
    out.reset = s.first_packet;
    s.first_packet = false;
    if (out.added.empty() && out.removed.empty() && out.came.empty()) return false;
    in_the_order_of_a_set(out.added);
    in_the_order_of_a_set(out.removed);
    // progressChanged is gone through, and what is visible of it put into the packet's map.
    std::sort(out.came.begin(), out.came.end());
    for (const auto& [when, a] : out.came) out.progress.push_back(a);
    in_the_order_of_a_set(out.progress, s.buckets);
    in_the_order_of_a_set(out.progress);
    return true;
}

bool Advancements::select_tab(u32 advancement) {
    if (UNLIKELY(is_none())) return false;
    Now& s = state_->now;
    const u16 was = s.tab;
    const bool root = advancement != advancement::kNone && kRows[advancement].parent == advancement::kNone;
    s.tab = static_cast<u16>(root && advancement::shown(advancement) ? advancement : advancement::kNone);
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
        [[maybe_unused]] const bool fits = frame_raw(frame_, threshold, {body.data, body.len});
        DCHECK(fits);  // (all there is comes to 463 KB)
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

namespace {

constexpr u8 kVersion = 1;
constexpr u32 kCriterionBytes = 4 + 8;

}  // namespace

void Advancements::save(base::ByteBuf& out) const {
    const Now& s = state_->now;
    u32 n = 0;
    for (const u64 word : s.met) n += static_cast<u32>(std::popcount(word));
    if (n == 0) return;  // ("if (progress.hasProgress())": of none there is nothing to be said, as of a player that is new)
    u8* p = put_be32(put_u8(out.reserve(1 + 4 + usize{n} * kCriterionBytes), kVersion), n);
    for (u32 w = 0; w < kCriterionWords; ++w)
        each_bit(s.met[w], w * 64, [&](u32 c) {
            const i64 seconds = std::chrono::floor<std::chrono::seconds>(std::chrono::milliseconds(met_at(c))).count();
            p = put_be64(put_be32(p, table::kKeyOf[c]), static_cast<u64>(seconds));
        });
    out.commit(p);
}

bool Advancements::load(std::span<const u8> bytes) {
    if (UNLIKELY(is_none())) return false;
    state_->now = fresh();
    Reader r(bytes);
    const u8 version = r.u8v();
    const u32 n = r.be32();
    if (!r.ok || version != kVersion || r.remaining() != u64{n} * kCriterionBytes) return false;
    u32 gone = 0;
    for (u32 i = 0; i < n; ++i) {
        const u32 key = r.be32();
        const i64 seconds = std::clamp(static_cast<i64>(r.be64()), -kMostSeconds, kMostSeconds);
        const u16* const at = std::lower_bound(std::begin(table::kByKey), std::end(table::kByKey), key,
                                               [](u16 c, u32 wanted) { return table::kKeyOf[c] < wanted; });
        if (at == std::end(table::kByKey) || table::kKeyOf[*at] != key) {
            ++gone;
            continue;
        }
        // applyFrom: what it says is there, is to be told, and its tree looked at - done or not
        award(*at, seconds * 1000);
        state_->now.trees |= static_cast<u8>(1u << kRows[table::kAdvancementOf[*at]].root);
    }
    // "Ignored advancement '{}' in progress file {} - it doesn't exist anymore?"
    if (gone) LOG_WARN("%u criteria that a player had met are no longer any: they are left out", gone);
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

// AdvancementRewards.grant - no advancement of the pack gives loot or runs a function -, then "if (display.announceToChat() &&
// getGameRules().get(SHOW_ADVANCEMENT_MESSAGES)) playerList.broadcastSystemMessage(display.type().createAnnouncement(...),
// false)".
void Game::reward_advancement(u32 pi, u32 advancement) {
    const advancement::Reward reward = advancement::reward(advancement);
    give_experience_points(pi, reward.experience);
    if (reward.recipe != advancement::kNone) {
        const RecipeNumber recipe = recipe_of_the_jar(reward.recipe);  // (kNoRecipe is none to award: byKey(...).ifPresent)
        award_recipes(pi, {&recipe, 1});
    }
    const u32 flags = kRows[advancement].flags;
    if (!(flags & table::kAnnounced) || !show_advancement_messages_) return;
    static constexpr std::string_view kAnnouncements[] = {"chat.type.advancement.task", "chat.type.advancement.challenge",
                                                          "chat.type.advancement.goal"};
    broadcast_system(
        Text::translatable(kAnnouncements[flags & table::kFrame]).arg(display_name(pi)).arg(advancement::name(advancement)));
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
// there (unpack_traveller).
void Game::tell_advancements() {
    usize wait = 0;
    for (const entity::Handle who : advancements_changed_) {
        const u32 pi = ents_.resolve(who);
        if (pi >= players_.size()) continue;  // (it has left)
        if ((ents_.flags[pi] & entity::flag::kGone) || (dirty_[pi] & kLeaving)) {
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
