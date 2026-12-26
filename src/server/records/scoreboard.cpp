// SPDX-License-Identifier: GPL-3.0-or-later
// The store of the scoreboard: Scoreboard and ServerScoreboard (docs/conventions/records.md, "The scoreboard"), method by method,
// with their broadcasts written into a log. Nothing here knows of a game: how one tells its players is
// server/records/scoreboard_game.cpp, the file scoreboard_file.cpp, the commands server/commands/scoreboard.cpp.
#include "server/records/scoreboard.hpp"

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "proto/gen/current.hpp"
#include "proto/packets.hpp"
#include "server/custom_bars.hpp"
#include "server/records/name_table.hpp"
#include "server/records/scoreboard_state.hpp"
#include "world/block.hpp"

namespace server {

namespace cb = proto::cb;

// ---------------------------------------------------------------------------- criteria

namespace criterion {

namespace {

constexpr std::string_view kOwnNames[] = {
    "dummy", "trigger", "deathCount", "playerKillCount", "totalKillCount", "health", "food", "air", "armor", "xp", "level"};
static_assert(std::size(kOwnNames) == kTeamKill - kOwn);

// What a statistic of that kind counts, by its id: "minecraft:stone".
std::string value_name(u32 type, u32 value) {
    namespace g = stat::gen;
    if (type == g::kCustom) return "minecraft:" + std::string(g::kCustomNames[value]);
    if (type == g::kMined) return std::string(world::block_name(value));
    if (type == g::kKilled || type == g::kKilledBy) return std::string(world::entity_type_name(value));
    return std::string(world::item_name(value));
}

u32 value_named(u32 type, const std::string& id) {
    namespace g = stat::gen;
    if (type == g::kMined) return world::find_block(id);
    if (type == g::kKilled || type == g::kKilledBy) return world::find_entity_type(id);
    if (type != g::kCustom) return world::find_item(id);
    for (u32 i = 0; i < g::kCustomCount; ++i)
        if (id == "minecraft:" + std::string(g::kCustomNames[i])) return i;
    return world::kNoId;
}

// Identifier.bySeparator(s, '.'): "minecraft.stone", ".stone" and "stone" are one. False: it is no identifier, and `why` says
// so in the words of the exception.
bool by_dot(std::string_view s, std::string& out, std::string* why) {
    const usize dot = s.find('.');
    const std::string ns(dot == std::string_view::npos || dot == 0 ? std::string_view("minecraft") : s.substr(0, dot));
    const std::string path(dot == std::string_view::npos ? s : s.substr(dot + 1));
    const auto plain = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
    };
    // (createUntrusted: the namespace is asked first)
    if (!std::all_of(ns.begin(), ns.end(), plain)) {
        if (why) *why = "Non [a-z0-9_.-] character in namespace of identifier: " + ns + ":" + path;
        return false;
    }
    if (!std::all_of(path.begin(), path.end(), [&](char c) { return plain(c) || c == '/'; })) {
        if (why) *why = "Non [a-z0-9/._-] character in path of location: " + ns + ":" + path;
        return false;
    }
    out = ns + ":" + path;
    return true;
}

}  // namespace

std::string name(Id id) {
    if (id >= kOwn) {
        if (id < kTeamKill) return std::string(kOwnNames[id - kOwn]);
        if (id < kKilledByTeam) return "teamkill." + std::string(kTeamColors[id - kTeamKill]);
        return "killedByTeam." + std::string(kTeamColors[id - kKilledByTeam]);
    }
    // Stat.buildName: the kind's id and the value's, each with a point for its colon
    std::string value = value_name(stat::type_of(id), stat::value_of(id));
    std::replace(value.begin(), value.end(), ':', '.');
    return "minecraft." + std::string(stat::gen::kTypeNames[stat::type_of(id)]) + ":" + value;
}

bool by_name(std::string_view name, Id& out, std::string* why) {
    // "CRITERIA_CACHE.get(name)" first - which has every statistic somebody has named or counted since the server began, too:
    // they are found below all the same.
    for (u32 i = 0; i < std::size(kOwnNames); ++i)
        if (name == kOwnNames[i]) return out = kOwn + i, true;
    for (u32 i = 0; i < 16; ++i) {
        if (name.starts_with("teamkill.") && name.substr(9) == kTeamColors[i]) return out = kTeamKill + i, true;
        if (name.starts_with("killedByTeam.") && name.substr(13) == kTeamColors[i]) return out = kKilledByTeam + i, true;
    }
    const usize colon = name.find(':');
    if (colon == std::string_view::npos) return false;
    std::string type, value;
    if (!by_dot(name.substr(0, colon), type, why)) return false;
    u32 kind = 0;
    while (kind < stat::gen::kTypeCount && type != "minecraft:" + std::string(stat::gen::kTypeNames[kind])) ++kind;
    if (kind == stat::gen::kTypeCount) return false;
    if (!by_dot(name.substr(colon + 1), value, why)) return false;
    const u32 id = value_named(kind, value);
    if (id == world::kNoId || !stat::valid(stat::of(static_cast<stat::gen::Type>(kind), id))) return false;
    out = stat::of(static_cast<stat::gen::Type>(kind), id);
    return true;
}

void each_name(const std::function<void(const std::string&)>& fn) {
    for (Id id = kOwn; id < kEnd; ++id) fn(name(id));
    for (u32 type = 0; type < stat::gen::kTypeCount; ++type)
        for (u32 value = 0; value < stat::gen::kTypeValues[type]; ++value)
            fn(name(stat::of(static_cast<stat::gen::Type>(type), value)));
}

}  // namespace criterion

// ---------------------------------------------------------------------------- the log

void ScoreLog::begin_piece(usize room) {
    pieces_.push_back(std::make_shared<Piece>(std::max(room, kPiece)));
    pieces_.back()->begin = end_;
    while (pieces_.size() > 1 && end_ - pieces_.front()->begin > kKept) pieces_.pop_front();
}

ScoreLog::Piece* ScoreLog::holding(u64 stands) const {
    for (usize i = pieces_.size(); i-- > 0;)
        if (stands >= pieces_[i]->begin) return pieces_[i].get();
    return nullptr;
}

void ScoreLog::kill(u64 stands) {
    if (Piece* const p = holding(stands))
        std::atomic_ref<u8>(p->bytes[stands - p->begin + offsetof(Record, dead)]).store(1, std::memory_order_relaxed);
}

void ScoreLog::since(u64 from, std::vector<Stretch>& out) const {
    for (const std::shared_ptr<Piece>& p : pieces_) {
        const u64 end = p->begin + p->used;
        if (end <= from) continue;
        const usize skip = from > p->begin ? static_cast<usize>(from - p->begin) : 0;
        out.push_back({p, p->bytes.get() + skip, p->bytes.get() + p->used});
    }
}

void ScoreboardSeen::hear(std::span<const u8> body) {
    proto::Reader r(body.data(), body.size());
    const u32 id = r.varint();
    if (id != cb::SetObjective::kId && id != cb::SetPlayerTeam::kId) return;
    std::unordered_set<std::string>& names = id == cb::SetObjective::kId ? objectives : teams;
    std::string name(r.str(body.size()));
    const u8 method = r.u8v();  // (both begin so, and 0 and 1 are the same in both)
    if (method == cb::SetObjective::kAdd)
        names.insert(std::move(name));
    else if (method == cb::SetObjective::kRemove)
        names.erase(name);
}

// ---------------------------------------------------------------------------- the state

namespace {

cb::NumberFormatView view(const NumberFormat& f) { return {static_cast<cb::NumberFormatView::Kind>(f.kind), f.tag}; }
static_assert(static_cast<u8>(NumberFormat::kNone) == static_cast<u8>(cb::NumberFormatView::kNone) &&
              static_cast<u8>(NumberFormat::kFixed) == static_cast<u8>(cb::NumberFormatView::kFixed));

cb::SetObjective set_objective(const Objective& o, cb::SetObjective::Method method) {
    return {o.name, method, o.title, o.hearts, view(o.format)};
}
cb::SetScore set_score(std::string_view owner, const Objective& o, const Score& s) {
    return {owner, o.name, s.value, s.display(), view(s.format())};
}

std::vector<u8> plain_text(std::string_view text) {  // Component.literal(text), as it is kept
    base::ByteBuf out;
    nbt::Writer w(out);
    w.root(nbt::kString);
    w.put_string(text);
    return {out.data, out.data + out.len};
}

}  // namespace

Scoreboard::One* Scoreboard::Holder::find(u32 number) {
    const auto at = std::lower_bound(scores.begin(), scores.end(), number, [](const One& s, u32 n) { return s.number < n; });
    return at != scores.end() && at->number == number ? &*at : nullptr;
}
Scoreboard::One& Scoreboard::Holder::make(u32 number) {
    const auto at = std::lower_bound(scores.begin(), scores.end(), number, [](const One& s, u32 n) { return s.number < n; });
    One made;
    made.number = number;
    return *scores.insert(at, std::move(made));
}
bool Scoreboard::Holder::drop(u32 number) {
    One* const s = find(number);
    if (s) scores.erase(scores.begin() + (s - scores.data()));
    return s != nullptr;
}

template <class P>
u64 Scoreboard::State::log(const P& packet) {
    const u64 stands = told.add(packet);
    // (What is no score is told where it stands among them: of an objective that is hidden and shown again the scores are said
    // behind that.)
    if constexpr (!std::is_same_v<P, cb::SetScore>) unheard = told.end();
    b.logged_.store(told.end(), std::memory_order_release);
    return stands;
}

void Scoreboard::State::name_known(std::string_view name, bool comes) {
    if (Uuid id; uuid_of_holder(name, id)) b.uuids_.fetch_add(comes ? 1u : ~0u, std::memory_order_relaxed);
}

void Scoreboard::State::criterion_changed(criterion::Id id) {
    const u32 i = criterion::index_of(id);
    const auto at = by_criterion.find(id);
    const bool some = at != by_criterion.end() && !at->second.empty();
    const bool shows = some && std::ranges::any_of(at->second, [](const Kept* o) { return o->o.auto_update; });
    const auto write = [&](std::atomic<u64>& word, bool set) {
        const u64 bit = u64{1} << (i % 64);
        if (set)
            word.fetch_or(bit, std::memory_order_relaxed);
        else
            word.fetch_and(~bit, std::memory_order_relaxed);
    };
    write(b.wanted_[i / 64], some);
    write(b.named_[i / 64], shows);
    if (!some && at != by_criterion.end()) by_criterion.erase(at);
}

void Scoreboard::State::team_changed() {
    view.reset();
    dirty = true;
    b.teams_changed_.fetch_add(1, std::memory_order_release);
}
void Scoreboard::State::teams_moved() {
    roll.reset();
    since.clear();
    team_changed();
}
// (As many changes as there are members, and the roll is due: so what one of them costs is what it takes to sort one more name.)
void Scoreboard::State::member_moved(std::string_view member, u16 team) {
    if (roll && since.size() >= std::max<usize>(64, roll->members.size())) return teams_moved();
    if (roll) since.push_back({std::string(member), team});
    dirty = true;
    b.teams_changed_.fetch_add(1, std::memory_order_release);
}

// listPlayerScores(objective)
template <class F>
void Scoreboard::State::each_score(const Kept& of, F&& fn) const {
    u32 left = of.scores;
    if (left == 0) return;
    holders.down_until([&](Holder& who) {
        if (One* const s = who.find(of.o.number)) fn(who, *s), --left;
        return left == 0;
    });
}

// ServerScoreboard.getStartTrackingPackets
template <class Put>
void Scoreboard::State::put_objective(const Kept& o, Put&& put) const {
    put(set_objective(o.o, cb::SetObjective::kAdd));
    for (u32 slot = 0; slot < display_slot::kCount; ++slot)
        if (shown[slot] == &o) put(cb::SetDisplayObjective{slot, o.o.name});
    each_score(o, [&](const Holder& who, const One& s) { put(set_score(who.name, o.o, s.score)); });
}

// startTrackingObjective: everybody is told of it, and of every score of it.
void Scoreboard::State::track(Kept& o) {
    log(set_objective(o.o, cb::SetObjective::kAdd));
    for (u32 slot = 0; slot < display_slot::kCount; ++slot)
        if (shown[slot] == &o) log(cb::SetDisplayObjective{slot, o.o.name});
    each_score(o, [&](const Holder& who, One& s) { log_score(who, o, s); });
    o.tracked = true, ++tracked;
}

// stopTrackingObjective: "getStopTrackingPackets" - which tells of the slots it is in still, too.
void Scoreboard::State::untrack(Kept& o) {
    log(set_objective(o.o, cb::SetObjective::kRemove));
    for (u32 slot = 0; slot < display_slot::kCount; ++slot)
        if (shown[slot] == &o) log(cb::SetDisplayObjective{slot, o.o.name});
    o.tracked = false, --tracked;
}

// ServerScoreboard.setDisplayObjective
void Scoreboard::State::show(u32 slot, Kept* o) {
    Kept* const old = shown[slot];
    shown[slot] = o;
    const std::string_view name = o ? std::string_view(o->o.name) : std::string_view();
    if (old != o && old != nullptr) {
        if (std::count(shown.begin(), shown.end(), old) > 0)  // getObjectiveDisplaySlotCount
            log(cb::SetDisplayObjective{slot, name});
        else
            untrack(*old);
    }
    if (o != nullptr) {
        if (o->tracked)
            log(cb::SetDisplayObjective{slot, name});
        else
            track(*o);
    }
    dirty = true;
}

// The packet of a score, and that whatever was said of the same score before need not be said any more to who has not heard it.
void Scoreboard::State::log_score(const Holder& who, const Kept& of, One& one) {
    const cb::SetScore packet = set_score(who.name, of.o, one.score);
    if (one.logged > unheard && told.write_over(one.logged - 1, packet)) return;
    if (one.logged) told.kill(one.logged - 1);
    one.logged = log(packet) + 1;
}

// ServerScoreboard.onScoreChanged
void Scoreboard::State::score_changed(const Holder& who, const Kept& of, One& one) {
    if (of.tracked) log_score(who, of, one);
    dirty = true;
}

// ServerScoreboard.onPlayerRemoved, of a holder that is out of the table.
void Scoreboard::State::holder_removed(std::string_view name) {
    name_known(name, false);
    if (tracked != 0) log(cb::ResetScore{name, false, {}});
    dirty = true;
}

Scoreboard::Holder& Scoreboard::State::holder(std::string_view name) {  // getOrCreatePlayerInfo
    if (Holder* who = holders.find(name)) return *who;
    auto made = std::make_unique<Holder>();
    made->name = name;
    name_known(name, true);
    return holders.put(std::move(made));
}

// A HashSet's order of a team's members: that of their hashes, and of two in one bucket the one who came first.
std::vector<const Scoreboard::State::Member*> Scoreboard::State::members_of(const Group& g) const {
    std::vector<const Member*> all(g.members.begin(), g.members.end());
    std::sort(all.begin(), all.end(), [](const Member* a, const Member* b2) { return a->since < b2->since; });
    std::vector<u32> hashes;
    hashes.reserve(all.size());
    for (const Member* m : all) hashes.push_back(java_string_hash(m->name));
    std::vector<const Member*> out;
    out.reserve(all.size());
    for (const u32 i : hash_map_order(hashes, g.most)) out.push_back(all[i]);
    return out;
}

// ClientboundSetPlayerTeamPacket.createAddOrModifyPacket
template <class Put>
void Scoreboard::State::put_team(const Group& g, bool made, Put&& put) const {
    const Team& t = g.team;
    std::vector<std::string_view> names;
    if (made)
        for (const Member* m : members_of(g)) names.push_back(m->name);
    using P = cb::SetPlayerTeam;
    put(P{t.name, made ? P::kAdd : P::kChange, t.display_name, t.prefix, t.suffix, t.name_tags, t.collision, t.color,
          static_cast<u8>((t.friendly_fire ? P::kFriendlyFire : 0) | (t.see_friendly_invisibles ? P::kSeeInvisibles : 0)),
          names});
}

// removePlayerFromTeam(player, team)
void Scoreboard::State::leave(std::string_view name) {
    const std::unique_ptr<Member> m = members.take(name);
    Group& g = *m->of;
    g.members[m->at] = g.members.back();
    g.members[m->at]->at = m->at;
    g.members.pop_back();
    name_known(name, false);
    const std::string_view who[1] = {m->name};
    log(cb::SetPlayerTeam{g.team.name, cb::SetPlayerTeam::kLeave, {}, {}, {}, 0, 0, cb::SetPlayerTeam::kNoColor, 0, who});
    member_moved(name, 0);
}

// ---------------------------------------------------------------------------- held: objectives

Scoreboard::Scoreboard() : s_(std::make_unique<State>(*this)) {}
Scoreboard::~Scoreboard() = default;

Scoreboard::Held::Held(Scoreboard& board) : lock_(board.mutex_), s_(*board.s_) {}

const Objective* Scoreboard::Held::objective(std::string_view name) const {
    const Kept* o = s_.objectives.find(name);
    return o ? &o->o : nullptr;
}
u32 Scoreboard::Held::objectives() const { return s_.objectives.size(); }
void Scoreboard::Held::each_objective(const std::function<void(const Objective&)>& fn) const {
    s_.objectives.down([&](const Kept& o) { fn(o.o); });
}

bool Scoreboard::Held::add_objective(Objective made) {
    if (s_.objectives.find(made.name)) return false;
    auto kept = std::make_unique<Kept>();
    kept->name = made.name;
    kept->o = std::move(made);
    kept->o.number = ++s_.numbers;
    if (kept->o.title.empty()) kept->o.title = plain_text(kept->name);
    s_.by_criterion[kept->o.criterion].push_back(kept.get());
    s_.by_number[kept->o.number] = kept.get();
    s_.criterion_changed(kept->o.criterion);
    s_.objectives.put(std::move(kept));
    s_.dirty = true;  // onObjectiveAdded: nobody is told of one that is not shown
    return true;
}

void Scoreboard::Held::remove_objective(std::string_view name) {
    const std::unique_ptr<Kept> o = s_.objectives.take(name);
    if (!o) return;
    for (u32 slot = 0; slot < display_slot::kCount; ++slot)
        if (s_.shown[slot] == o.get()) s_.show(slot, nullptr);
    std::erase(s_.by_criterion[o->o.criterion], o.get());
    s_.criterion_changed(o->o.criterion);
    // (Whoever had a score of this one alone is a holder still: "playerScore.remove(objective)" and no more.)
    s_.each_score(*o, [&](Holder& who, const One&) { who.drop(o->o.number); });
    s_.by_number.erase(o->o.number);
    if (o->tracked) s_.untrack(*o);  // onObjectiveRemoved
    s_.dirty = true;
}

bool Scoreboard::Held::change_objective(std::string_view name, const std::function<void(Objective&)>& fn) {
    Kept* const o = s_.objectives.find(name);
    if (!o) return false;
    Objective next = o->o;
    fn(next);
    o->o.title = std::move(next.title), o->o.format = std::move(next.format);
    o->o.hearts = next.hearts, o->o.auto_update = next.auto_update;
    s_.criterion_changed(o->o.criterion);
    if (o->tracked) s_.log(set_objective(o->o, cb::SetObjective::kChange));  // onObjectiveChanged
    s_.dirty = true;
    return true;
}

const Objective* Scoreboard::Held::shown(u32 slot) const { return s_.shown[slot] ? &s_.shown[slot]->o : nullptr; }
void Scoreboard::Held::show(u32 slot, std::string_view objective) {
    s_.show(slot, objective.empty() ? nullptr : s_.objectives.find(objective));
}

// ---------------------------------------------------------------------------- held: scores

const Score* Scoreboard::Held::score(std::string_view holder, std::string_view objective) const {
    Holder* const who = s_.holders.find(holder);
    const Kept* const o = who ? s_.objectives.find(objective) : nullptr;
    const One* const s = o ? who->find(o->o.number) : nullptr;
    return s ? &s->score : nullptr;
}
const Score* Scoreboard::Held::score(std::string_view holder, const Objective& objective) const {
    Holder* const who = s_.holders.find(holder);
    const One* const s = who ? who->find(objective.number) : nullptr;
    return s ? &s->score : nullptr;
}
u32 Scoreboard::Held::holders() const { return s_.holders.size(); }
std::vector<std::string> Scoreboard::Held::tracked() const {
    std::vector<std::string> out;
    out.reserve(s_.holders.size());
    s_.holders.up([&](const Holder& who) { out.push_back(who.name); });  // "playerScores.keySet().stream()"
    return out;
}

// listPlayerScores(holder): in vanilla an Object2IntOpenHashMap of objects without a hashCode of their own, so in no order that
// is the same twice - here in the order the objectives were made.
void Scoreboard::Held::scores_of(std::string_view holder, const std::function<void(const Objective&, const Score&)>& fn) const {
    const Holder* const who = s_.holders.find(holder);
    if (!who) return;
    for (const One& s : who->scores) fn(s_.by_number.at(s.number)->o, s.score);
}
void Scoreboard::Held::scores_in(std::string_view objective,
                                 const std::function<void(const std::string&, const Score&)>& fn) const {
    if (const Kept* const o = s_.objectives.find(objective))
        s_.each_score(*o, [&](const Holder& who, const One& s) { fn(who.name, s.score); });
}

void Scoreboard::Held::reset(std::string_view holder) {
    const std::unique_ptr<Holder> who = s_.holders.take(holder);
    if (!who) return;
    for (const One& s : who->scores) --s_.by_number.at(s.number)->scores;
    s_.holder_removed(holder);
}
void Scoreboard::Held::reset(std::string_view holder, std::string_view objective) {
    Holder* const who = s_.holders.find(holder);
    Kept* const o = s_.objectives.find(objective);
    if (!who || !o) return;
    const bool removed = who->drop(o->o.number);
    if (removed) --o->scores;
    if (who->scores.empty()) {
        s_.holders.take(holder);
        s_.holder_removed(holder);
    } else if (removed) {  // onPlayerScoreRemoved
        if (o->tracked) s_.log(cb::ResetScore{holder, true, o->o.name});
        s_.dirty = true;
    }
}

Scoreboard::Held::Access Scoreboard::Held::access(std::string_view holder, const Objective& objective, bool force) {
    Access a;
    a.s_ = &s_;
    Kept* const of = s_.objectives.find(objective.name);
    a.of_ = of;
    a.writable_ = force || !criterion::read_only(objective.criterion);
    a.who_ = &s_.holder(holder);
    if (!a.who_->find(objective.number)) a.who_->make(objective.number), ++of->scores, a.fresh_ = true;
    return a;
}

void Scoreboard::Held::of_criterion(criterion::Id id, std::string_view holder, const std::function<void(Access&)>& fn) {
    const auto at = s_.by_criterion.find(id);
    if (at == s_.by_criterion.end()) return;
    for (const Kept* o : at->second) {
        Access a = access(holder, o->o, true);
        fn(a);
    }
}

Scoreboard::One& Scoreboard::Held::Access::one() const { return *who_->find(of_->o.number); }
void Scoreboard::Held::Access::send() {  // sendScoreToPlayers
    s_->score_changed(*who_, *of_, one());
    fresh_ = false;
}
i32 Scoreboard::Held::Access::get() const { return one().score.value; }
bool Scoreboard::Held::Access::set(i32 value, std::span<const u8> called) {
    if (!writable_) return false;  // "throw new IllegalStateException("Cannot modify read-only score")"
    Score& s = one().score;
    bool changed = fresh_;
    if (of_->o.auto_update && !called.empty() && !std::ranges::equal(called, s.display())) {
        if (!s.face) s.face = std::make_unique<Score::Face>();
        s.face->display.assign(called.begin(), called.end());
        changed = true;
    }
    if (value != s.value) s.value = value, changed = true;
    if (changed) send();
    return true;
}
bool Scoreboard::Held::Access::locked() const { return one().score.locked; }
void Scoreboard::Held::Access::lock(bool locked) {
    one().score.locked = locked;
    if (fresh_) send();
    s_->dirty = true;  // onScoreLockChanged
}
void Scoreboard::Held::Access::display(std::span<const u8> name) {
    Score& s = one().score;
    if (!fresh_ && std::ranges::equal(name, s.display())) return;
    if (!s.face && !name.empty()) s.face = std::make_unique<Score::Face>();
    if (s.face) s.face->display.assign(name.begin(), name.end());
    send();
}
void Scoreboard::Held::Access::format(const NumberFormat& format) {
    Score& s = one().score;
    if (!s.face && format.kind != NumberFormat::kNone) s.face = std::make_unique<Score::Face>();
    if (s.face) s.face->format = format;
    send();
}

void Scoreboard::Held::entity_gone(std::string_view uuid) {
    reset(uuid);
    leave_team(uuid);
}

// ---------------------------------------------------------------------------- held: teams

const Team* Scoreboard::Held::team(std::string_view name) const {
    const State::Group* g = s_.teams.find(name);
    return g ? &g->team : nullptr;
}
void Scoreboard::Held::each_team(const std::function<void(const Team&)>& fn) const {
    s_.teams.down([&](const State::Group& g) { fn(g.team); });
}
std::vector<std::string> Scoreboard::Held::members(std::string_view team) const {
    std::vector<std::string> out;
    if (const State::Group* g = s_.teams.find(team))
        for (const State::Member* m : s_.members_of(*g)) out.push_back(m->name);
    return out;
}
std::string Scoreboard::Held::team_of(std::string_view member) const {
    const State::Member* const m = s_.members.find(member);
    return m ? m->of->name : std::string();
}

bool Scoreboard::Held::add_team(Team made) {
    if (s_.teams.find(made.name)) return false;
    auto g = std::make_unique<State::Group>();
    g->name = made.name;
    g->team = std::move(made);
    // PlayerTeam's constructor: "displayName = Component.literal(name)", and nothing before and behind a member's name.
    if (g->team.display_name.empty()) g->team.display_name = plain_text(g->name);
    if (g->team.prefix.empty()) g->team.prefix = plain_text({});
    if (g->team.suffix.empty()) g->team.suffix = plain_text({});
    const State::Group& now = s_.teams.put(std::move(g));
    s_.put_team(now, true, [&](const auto& packet) { s_.log(packet); });  // onTeamAdded
    s_.teams_moved();
    return true;
}

void Scoreboard::Held::remove_team(std::string_view name) {
    const std::unique_ptr<State::Group> g = s_.teams.take(name);
    if (!g) return;
    for (const State::Member* m : g->members) {
        s_.name_known(m->name, false);
        s_.members.take(m->name);
    }
    s_.log(cb::SetPlayerTeam{g->team.name, cb::SetPlayerTeam::kRemove, {}, {}, {}, 0, 0, cb::SetPlayerTeam::kNoColor, 0, {}});
    s_.teams_moved();
}

bool Scoreboard::Held::change_team(std::string_view name, const std::function<void(Team&)>& fn) {
    State::Group* const g = s_.teams.find(name);
    if (!g) return false;
    fn(g->team);
    g->team.name = g->name;
    s_.put_team(*g, false, [&](const auto& packet) { s_.log(packet); });  // onTeamChanged
    s_.team_changed();
    return true;
}

bool Scoreboard::Held::join_team(std::string_view member, std::string_view team) {
    State::Group* const g = s_.teams.find(team);
    if (!g) return false;
    // "if (getPlayersTeam(player) != null) removePlayerFromTeam(player)": of the very team, too
    if (s_.members.find(member)) s_.leave(member);
    auto m = std::make_unique<State::Member>();
    m->name = member;
    m->of = g;
    m->at = static_cast<u32>(g->members.size());
    m->since = ++s_.joined;
    s_.name_known(member, true);
    g->members.push_back(&s_.members.put(std::move(m)));
    g->most = std::max(g->most, static_cast<u32>(g->members.size()));
    const std::string_view who[1] = {member};
    s_.log(cb::SetPlayerTeam{g->team.name, cb::SetPlayerTeam::kJoin, {}, {}, {}, 0, 0, cb::SetPlayerTeam::kNoColor, 0, who});
    s_.member_moved(member, g->number);
    return true;
}

bool Scoreboard::Held::leave_team(std::string_view member) {
    if (!s_.members.find(member)) return false;
    s_.leave(member);
    return true;
}

// ---------------------------------------------------------------------------- telling

void Scoreboard::Held::read(u64 from, Reading& out) const {
    s_.unheard = s_.told.end();
    if (from < s_.told.begin() || from > s_.told.end()) {
        out.lost = true;
        return all(out);
    }
    s_.told.since(from, out.log);
    out.to = s_.told.end();
}

void Scoreboard::Held::all(Reading& out) const {
    s_.unheard = s_.told.end();
    const auto put = [&](const auto& packet) {
        u8* const at = out.all.reserve(ScoreLog::room_for(5 + packet.bound()));
        out.all.len += static_cast<u32>(ScoreLog::write(at, packet));
    };
    s_.teams.down([&](const State::Group& g) { s_.put_team(g, true, put); });
    for (u32 slot = 0; slot < display_slot::kCount; ++slot) {
        const Kept* const o = s_.shown[slot];
        const bool told = o && std::find(s_.shown.begin(), s_.shown.begin() + slot, o) != s_.shown.begin() + slot;
        if (o && !told) s_.put_objective(*o, put);
    }
    out.to = s_.told.end();
}

bool uuid_of_holder(std::string_view name, Uuid& id) {
    if (name.size() != 36) return false;
    u64 half[2] = {0, 0};
    u32 digits = 0;
    for (usize i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
            continue;
        }
        const u32 v = c >= '0' && c <= '9'   ? static_cast<u32>(c - '0')
                      : c >= 'a' && c <= 'f' ? static_cast<u32>(c - 'a') + 10
                                             : 16;
        if (v == 16) return false;
        half[digits / 16] = half[digits / 16] << 4 | v;
        ++digits;
    }
    id = {half[0], half[1]};
    return true;
}

u16 TeamRoll::of(std::string_view scoreboard_name) const {
    const auto at = std::lower_bound(members.begin(), members.end(), scoreboard_name,
                                     [](const auto& m, std::string_view name) { return m.first < name; });
    return at != members.end() && at->first == scoreboard_name ? at->second : 0;
}

std::shared_ptr<const TeamView> TeamView::nothing() {
    static const std::shared_ptr<const TeamView> none = [] {
        auto made = std::make_shared<TeamView>();
        made->teams.resize(1);
        auto roll = std::make_shared<TeamRoll>();
        roll->uuids = std::make_shared<entity::UuidTeams>();
        made->roll = std::move(roll);
        return made;
    }();
    return none;
}

void Scoreboard::State::count_teams() {
    auto made = std::make_shared<TeamRoll>();
    made->uuids = std::make_shared<entity::UuidTeams>();
    made->members.reserve(members.size());
    u32 number = 0;
    teams.down([&](Group& g) {
        g.number = ++number <= 0xFFFF ? static_cast<u16>(number) : u16{0};  // (who is of a later one is of none, here)
        if (g.number == 0) return;
        for (const Member* m : g.members) {
            made->members.emplace_back(m->name, g.number);
            if (Uuid id; uuid_of_holder(m->name, id)) made->uuids->put(id, g.number);
        }
    });
    std::sort(made->members.begin(), made->members.end());
    roll = std::move(made);
    since.clear();
    view.reset();
}

void Scoreboard::teams(TeamsSeen& seen) {
    std::lock_guard<std::mutex> lock(mutex_);
    State& s = *s_;
    if (!s.roll) s.count_teams();
    if (!s.view) {
        auto made = std::make_shared<TeamView>();
        made->teams.resize(1);
        s.teams.down([&](const State::Group& g) {
            if (g.number != 0) made->teams.push_back(g.team);
        });
        made->roll = s.roll;
        s.view = std::move(made);
    }
    if (seen.view->roll != s.roll) seen.read = 0;
    seen.view = s.view;
    seen.news.assign(s.since.begin() + static_cast<std::ptrdiff_t>(seen.read), s.since.end());
    seen.read = s.since.size();
    seen.changed = teams_changed_.load(std::memory_order_relaxed);
}

bool Scoreboard::save(base::ByteBuf& out) {
    const Held held(*this);
    if (!s_->dirty) return false;
    held.write(out);
    s_->dirty = false;
    return true;
}
void Scoreboard::unsaved() {
    const std::lock_guard<std::mutex> lock(mutex_);
    s_->dirty = true;
}

}  // namespace server
