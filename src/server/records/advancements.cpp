// SPDX-License-Identifier: GPL-3.0-or-later
// Advancements (docs/conventions/records.md, "Advancements").
#include "server/records/advancements.hpp"

#include <algorithm>
#include <bit>
#include <chrono>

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

// The order in which a HashSet has what was put into it, one by one: by buckets - sixteen, and twice as many whenever more than
// three quarters of that are in it -, and in a bucket as they came. It is seen: a client lays out the tabs of its advancements in
// the order it was sent the roots. (Of the progress it makes a map of its own.)
void in_the_order_of_a_set(std::vector<u16>& all) {
    if (all.size() < 2) return;
    usize buckets = 16;
    while (all.size() * 4 > buckets * 3) buckets *= 2;
    const u32 mask = static_cast<u32>(buckets) - 1;
    std::stable_sort(all.begin(), all.end(), [mask](u16 a, u16 b) { return (kRows[a].hash & mask) < (kRows[b].hash & mask); });
}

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
        n.first_packet = true;
        return n;
    }();
    return kFresh;
}

Advancements::Advancements() : state_(std::make_unique_for_overwrite<State>()) { state_->now = fresh(); }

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

// AdvancementRequirements.test: of each of its lists one is met. (There is a list: gen_advancements.py.)
bool Advancements::complete(u32 advancement) const {
    const table::Row& row = kRows[advancement];
    const u64* const from = state_->now.met + (row.first >> 6);
    const u32 at = row.first & 63;
    const u64 met = at ? from[0] >> at | from[1] << (64 - at) : from[0];
    for (u32 i = 0; i < row.requirements; ++i)
        if (!(met & table::kRequirements[row.requirement + i])) return false;
    return true;
}

Advancements::Award Advancements::award(u32 criterion, i64 now) {
    Now& s = state_->now;
    if (has(s.met, criterion)) return Award::kNothing;  // AdvancementProgress.grantProgress
    const u32 a = table::kAdvancementOf[criterion];
    set_bit(s.met, criterion);
    state_->met_at[criterion] = now;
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

bool Advancements::news(News& out) {
    Now& s = state_->now;
    out.added.clear(), out.removed.clear(), out.progress.clear();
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
    for (u32 w = 0; w < kWords; ++w) {
        each_bit(s.changed[w] & s.visible[w], w * 64, [&](u32 a) { out.progress.push_back(static_cast<u16>(a)); });
        s.changed[w] = 0;
    }
    // Whoever has nothing yet is sent nothing, and that was its first packet all the same.
    out.reset = s.first_packet;
    s.first_packet = false;
    if (out.added.empty() && out.removed.empty() && out.progress.empty()) return false;
    in_the_order_of_a_set(out.added);
    in_the_order_of_a_set(out.removed);
    in_the_order_of_a_set(out.progress);
    return true;
}

bool Advancements::select_tab(u32 advancement) {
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

// ---------------------------------------------------------------------------- as a player's file keeps it
//
// A version, how many criteria are met, and each: what it is known by (gen_advancements._key: a number made of both its names,
// which stays what it is when a later version of the game puts advancements in between - the numbers of all of them go by their
// ids) and when it was met, in seconds: vanilla's file says it as "yyyy-MM-dd HH:mm:ss Z", and whoever comes back is told whole
// seconds.

namespace {

constexpr u8 kVersion = 1;
constexpr u32 kCriterionBytes = 4 + 8;
constexpr i64 kMostSeconds = 1'000'000'000'000;  // (what a file says is any number, and is told in milliseconds)

}  // namespace

void Advancements::save(base::ByteBuf& out) const {
    const Now& s = state_->now;
    u32 n = 0;
    for (const u64 word : s.met) n += static_cast<u32>(std::popcount(word));
    if (n == 0) return;  // ("if (progress.hasProgress())": of none there is nothing to be said, as of a player that is new)
    u8* p = put_be32(put_u8(out.reserve(1 + 4 + usize{n} * kCriterionBytes), kVersion), n);
    for (u32 w = 0; w < kCriterionWords; ++w)
        each_bit(s.met[w], w * 64, [&](u32 c) {
            const i64 seconds = std::chrono::floor<std::chrono::seconds>(std::chrono::milliseconds(state_->met_at[c])).count();
            p = put_be64(put_be32(p, table::kKeyOf[c]), static_cast<u64>(seconds));
        });
    out.commit(p);
}

bool Advancements::load(std::span<const u8> bytes) {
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
    players_[pi].listens = players_[pi].records.advancements.listens();
    note_advancements(pi);
}

// PlayerAdvancements.award. What is given for an advancement may award again - a recipe that is new to a player is something that
// happens to it (`recipe_unlocked`) -: by then all of this one is written, and it listens no more.
bool Game::award_criterion(u32 pi, u32 criterion) {
    Player& p = players_[pi];
    const Advancements::Award got = p.records.advancements.award(criterion, base::unix_ms());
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
        const RecipeNumber recipe = static_cast<RecipeNumber>(reward.recipe);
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
    Advancements& mine = players_[pi].records.advancements;
    if (mine.news(news)) send(pi, UpdateAdvancements{news, mine, show});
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
