// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard on the disk: <world>/scoreboard.bin (docs/conventions/records.md, "The scoreboard"), which the hub writes when
// it writes world.json and which is read as the world opens, before there is a game; and a vanilla world's, taken over once.
//
//   u8 version
//   objectives  VarInt n, each: name, criterion (by its name), title (a component's tag), u8 flags (1 hearts, 2
//   displayAutoUpdate),
//               format
//   holders     VarInt n, each: name, VarInt scores, each: VarInt which objective (as they stand above), i32 value, u8 flags (1
//               locked, 2 it has a face); a face: its display (a component's tag, or nothing), format
//   shown       VarInt n, each: u8 slot (display_slot), VarInt which objective
//   teams       VarInt n, each: name, title, prefix, suffix, u8 colour (0xFF: none), u8 flags (1 friendly fire, 2 friendly
//               invisibles), u8 name tags, u8 death messages, u8 collision, VarInt members, each: name
//
// A name, a component: VarInt how many bytes, the bytes. A format: u8 kind; of one that has a tag, that, as a component stands.
// Everything stands in the order vanilla's tables are written in and read again (their streams), so that what comes in the order
// of a table - the sidebar's packets, `objectives list` - is in the same order after a restart as it is there.
#include "base/log.hpp"
#include "base/platform.hpp"
#include "nbt/snbt.hpp"
#include "server/records/scoreboard_state.hpp"
#include "server/save/files.hpp"
#include "text/component.hpp"

namespace server {

namespace {

constexpr u8 kVersion = 1;

void put_varint(base::ByteBuf& out, u32 v) {
    u8* p = out.reserve(proto::kVarIntMaxBytes);
    out.commit(proto::put_varint(p, v));
}
void put_u8(base::ByteBuf& out, u8 v) { out.append(&v, 1); }
template <class Bytes>
void put_bytes(base::ByteBuf& out, const Bytes& bytes) {
    put_varint(out, static_cast<u32>(bytes.size()));
    out.append(reinterpret_cast<const u8*>(bytes.data()), bytes.size());
}
void put_format(base::ByteBuf& out, const NumberFormat& f) {
    put_u8(out, f.kind);
    if (f.kind == NumberFormat::kStyled || f.kind == NumberFormat::kFixed) put_bytes(out, f.tag);
}

// What is read: every count held against what is left of the file before room is made for it.
struct In {
    proto::Reader r;
    explicit In(std::span<const u8> bytes) : r(bytes) {}

    u32 count(u32 least) {  // of things that take `least` bytes each
        const u32 n = r.varint();
        if (n > r.remaining() / least) r.ok = false;
        return r.ok ? n : 0;
    }
    std::span<const u8> bytes() {
        const u32 n = count(1);
        return r.ok ? r.bytes(n) : std::span<const u8>();
    }
    std::string name() {
        const std::span<const u8> s = bytes();
        return {reinterpret_cast<const char*>(s.data()), s.size()};
    }
    // Of the file's own making - so of any size, as a score that was resolved in it may have made it -, and still read as
    // anybody's: what is no component any more is refused, not sent.
    std::vector<u8> tag(bool style, bool may_be_none = false) {
        const std::span<const u8> s = bytes();
        if (!r.ok || (s.empty() && may_be_none)) return {};
        nbt::Doc doc;
        base::ByteBuf out;
        if (doc.parse(s, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
            (style ? text::transcode_style(doc.root(), out) : text::transcode(doc.root(), out)) != text::Result::kOk) {
            r.ok = false;
            return {};
        }
        return {out.data, out.data + out.len};
    }
    u8 below(u32 most) {
        const u8 v = r.u8v();
        if (v >= most) r.ok = false;
        return v;
    }
    NumberFormat format() {
        NumberFormat f;
        f.kind = static_cast<NumberFormat::Kind>(below(NumberFormat::kNone + 1));
        if (r.ok && (f.kind == NumberFormat::kStyled || f.kind == NumberFormat::kFixed))
            f.tag = tag(f.kind == NumberFormat::kStyled);
        return f;
    }
};

// What a file holds, before any of it is in the store.
struct ReadScore {
    u32 objective;
    Score score;
};
struct ReadHolder {
    std::string name;
    std::vector<ReadScore> scores;
};
struct ReadTeam {
    Team team;
    std::vector<std::string> members;
};

}  // namespace

void Scoreboard::Held::write(base::ByteBuf& out) const {
    put_u8(out, kVersion);
    std::unordered_map<u32, u32> at;  // an objective's number -> which it is in the file
    put_varint(out, s_.objectives.size());
    s_.objectives.up([&](const Kept& o) {
        at.emplace(o.o.number, static_cast<u32>(at.size()));
        put_bytes(out, o.o.name);
        put_bytes(out, criterion::name(o.o.criterion));
        put_bytes(out, o.o.title);
        put_u8(out, static_cast<u8>((o.o.hearts ? 1 : 0) | (o.o.auto_update ? 2 : 0)));
        put_format(out, o.o.format);
    });
    // (packPlayerScores: a holder is there by its scores alone; one that has none is not there when the server is again.)
    u32 holders = 0;
    s_.holders.up([&](const Holder& who) { holders += !who.scores.empty(); });
    put_varint(out, holders);
    s_.holders.up([&](const Holder& who) {
        if (who.scores.empty()) return;
        put_bytes(out, who.name);
        put_varint(out, static_cast<u32>(who.scores.size()));
        for (const One& one : who.scores) {
            put_varint(out, at.at(one.number));
            u8* p = out.reserve(4);
            store_be32(p, static_cast<u32>(one.score.value));
            out.commit(p + 4);
            put_u8(out, static_cast<u8>((one.score.locked ? 1 : 0) | (one.score.face ? 2 : 0)));
            if (!one.score.face) continue;
            put_bytes(out, one.score.face->display);
            put_format(out, one.score.face->format);
        }
    });
    u32 shown = 0;
    for (const Kept* o : s_.shown) shown += o != nullptr;
    put_varint(out, shown);
    for (u32 slot = 0; slot < display_slot::kCount; ++slot) {
        if (!s_.shown[slot]) continue;
        put_u8(out, static_cast<u8>(slot));
        put_varint(out, at.at(s_.shown[slot]->o.number));
    }
    put_varint(out, s_.teams.size());
    s_.teams.up([&](const State::Group& g) {
        const Team& t = g.team;
        put_bytes(out, t.name);
        put_bytes(out, t.display_name), put_bytes(out, t.prefix), put_bytes(out, t.suffix);
        put_u8(out, t.color);
        put_u8(out, static_cast<u8>((t.friendly_fire ? 1 : 0) | (t.see_friendly_invisibles ? 2 : 0)));
        put_u8(out, t.name_tags), put_u8(out, t.death_messages), put_u8(out, t.collision);
        const std::vector<const State::Member*> members = s_.members_of(g);
        put_varint(out, static_cast<u32>(members.size()));
        for (const State::Member* m : members) put_bytes(out, m->name);
    });
}

bool Scoreboard::Held::read(std::span<const u8> bytes) {
    In in(bytes);
    if (in.r.u8v() != kVersion || !in.r.ok) return false;
    std::vector<Objective> objectives(in.count(6));
    for (Objective& o : objectives) {
        o.name = in.name();
        if (const std::string of = in.name(); !in.r.ok || !criterion::by_name(of, o.criterion)) return false;
        o.title = in.tag(false);
        const u8 flags = in.below(4);
        o.hearts = flags & 1, o.auto_update = flags & 2;
        o.format = in.format();
        if (!in.r.ok) return false;
    }
    std::vector<ReadHolder> holders(in.count(3));
    for (ReadHolder& who : holders) {
        who.name = in.name();
        who.scores.resize(in.count(6));
        for (ReadScore& s : who.scores) {
            s.objective = in.r.varint();
            s.score.value = static_cast<i32>(in.r.be32());
            const u8 flags = in.below(4);
            s.score.locked = flags & 1;
            if (flags & 2) {
                s.score.face = std::make_unique<Score::Face>();
                s.score.face->display = in.tag(false, true);
                s.score.face->format = in.format();
            }
            if (!in.r.ok || s.objective >= objectives.size()) return false;
        }
        if (!in.r.ok) return false;
    }
    std::vector<std::pair<u32, u32>> shown(in.count(2));
    for (auto& [slot, objective] : shown) {
        slot = in.below(display_slot::kCount), objective = in.r.varint();
        if (!in.r.ok || objective >= objectives.size()) return false;
    }
    std::vector<ReadTeam> teams(in.count(10));
    for (ReadTeam& t : teams) {
        t.team.name = in.name();
        t.team.display_name = in.tag(false), t.team.prefix = in.tag(false), t.team.suffix = in.tag(false);
        t.team.color = in.r.u8v();
        const u8 flags = in.below(4);
        t.team.friendly_fire = flags & 1, t.team.see_friendly_invisibles = flags & 2;
        t.team.name_tags = in.below(Team::kHideForOwnTeam + 1), t.team.death_messages = in.below(Team::kHideForOwnTeam + 1);
        t.team.collision = in.below(Team::kPushOwnTeam + 1);
        t.members.resize(in.count(1));
        for (std::string& m : t.members) m = in.name();
        if (!in.r.ok || (t.team.color >= std::size(kTeamColors) && t.team.color != Team::kNoColor)) return false;
    }
    if (!in.r.done()) return false;  // (a file that is cut off where a count stands, too: it read as one of nothing)

    std::vector<std::string> names;
    for (Objective& o : objectives) {
        names.push_back(o.name);
        add_objective(std::move(o));
    }
    for (ReadHolder& who : holders)
        for (ReadScore& s : who.scores) put_kept(who.name, names[s.objective], std::move(s.score));
    for (const auto& [slot, objective] : shown) show(slot, names[objective]);
    for (ReadTeam& t : teams) {
        const std::string name = t.team.name;
        add_team(std::move(t.team));
        for (const std::string& m : t.members) join_team(m, name);
    }
    begun();
    return true;
}

// Scoreboard.loadPlayerScore: "getOrCreatePlayerInfo(owner).setScore(objective, ...)"
void Scoreboard::Held::put_kept(std::string_view holder, std::string_view objective, Score score) {
    Kept* const o = s_.objectives.find(objective);
    if (!o) return;
    Holder& who = s_.holder(holder);
    One* there = who.find(o->o.number);
    if (!there) there = &who.make(o->o.number), ++o->scores;
    there->score = std::move(score);
}

// What the store was filled with nobody has to be told: whoever joins is told all there is, and nobody has yet.
void Scoreboard::Held::begun() {
    s_.told = ScoreLog(), s_.unheard = 0;
    s_.holders.down([](Holder& who) {
        for (One& one : who.scores) one.logged = 0;
    });
    s_.b.logged_.store(0, std::memory_order_release);
    s_.dirty = false;
}

// ---------------------------------------------------------------------------- a vanilla world's

namespace {

std::string string_of(nbt::Tag tag) { return tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : std::string(); }

// ComponentSerialization.CODEC. False: it is there and is none (or none this server reads).
bool component_of(nbt::Tag tag, std::vector<u8>& out) {
    if (!tag) return true;
    base::ByteBuf text;
    if (text::transcode(tag, text) != text::Result::kOk) return false;
    out.assign(text.data, text.data + text.len);
    return true;
}

// NumberFormatTypes.CODEC: by its `type` - a styled one's style stands beside that, a fixed one's text is its `value`.
bool format_of(nbt::Tag tag, NumberFormat& out) {
    if (!tag) return true;
    std::string type = string_of(tag.get("type"));
    if (type.starts_with("minecraft:")) type.erase(0, 10);
    if (type == "blank") {
        out.kind = NumberFormat::kBlank;
        return true;
    }
    if (type == "fixed") {
        out.kind = NumberFormat::kFixed;
        return tag.get("value") && component_of(tag.get("value"), out.tag);
    }
    base::ByteBuf style;
    if (type != "styled" || text::transcode_style(tag, style) != text::Result::kOk) return false;
    out.kind = NumberFormat::kStyled;
    out.tag.assign(style.data, style.data + style.len);
    return true;
}

// Codec.BOOL.optionalFieldOf(name, or_else)
bool bool_of(nbt::Tag tag, bool or_else) { return tag.numeric() ? tag.as_double() != 0 : or_else; }

// StringRepresentable.fromEnum, optional: by its name. False: there is none of that name.
template <usize N>
bool named(nbt::Tag tag, const std::string_view (&names)[N], u8& out) {
    if (!tag) return true;
    const std::string name = string_of(tag);
    const auto at = std::find(std::begin(names), std::end(names), name);
    if (at == std::end(names)) return false;
    out = static_cast<u8>(at - std::begin(names));
    return true;
}
constexpr std::string_view kVisibilities[] = {"always", "never", "hideForOtherTeams", "hideForOwnTeam"};
constexpr std::string_view kCollisions[] = {"always", "never", "pushOtherTeams", "pushOwnTeam"};

}  // namespace

// ServerScoreboard.load: the objectives, the scores, what is shown, the teams. (One entry that cannot be read is an error of the
// whole to vanilla, which then begins with an empty scoreboard; here it is one entry less.)
u32 Scoreboard::Held::import(nbt::Tag packed) {
    u32 left = 0;
    const auto each = [&](std::string_view list, auto&& take) {
        const nbt::Tag of = packed.get(list);
        if (of.type != nbt::kList) return;
        for (const nbt::Tag e : of.elements()) left += e.type != nbt::kCompound || !take(e);
    };
    each("Objectives", [&](nbt::Tag e) {
        Objective o;
        o.name = string_of(e.get("Name"));
        const std::string of = e.get("CriteriaName") ? string_of(e.get("CriteriaName")) : "dummy";
        static constexpr std::string_view kRenderTypes[] = {"integer", "hearts"};
        u8 render = 0;
        if (e.get("Name").type != nbt::kString || !criterion::by_name(of, o.criterion) || !e.get("DisplayName") ||
            !component_of(e.get("DisplayName"), o.title) || !named(e.get("RenderType"), kRenderTypes, render) ||
            !format_of(e.get("format"), o.format))
            return false;
        o.hearts = render == 1;
        o.auto_update = bool_of(e.get("display_auto_update"), false);
        return add_objective(std::move(o));
    });
    each("PlayerScores", [&](nbt::Tag e) {
        const std::string objective = string_of(e.get("Objective"));
        Score s;
        if (const nbt::Tag v = e.get("Score"); v.numeric()) s.value = v.as_int();
        s.locked = bool_of(e.get("Locked"), false);
        Score::Face face;
        if (e.get("Name").type != nbt::kString || !this->objective(objective) || !component_of(e.get("display"), face.display) ||
            !format_of(e.get("format"), face.format))
            return false;
        if (!face.display.empty() || face.format.kind != NumberFormat::kNone)
            s.face = std::make_unique<Score::Face>(std::move(face));
        put_kept(string_of(e.get("Name")), objective, std::move(s));
        return true;
    });
    if (const nbt::Tag slots = packed.get("DisplaySlots"); slots.type == nbt::kCompound)
        for (const nbt::Tag e : slots.entries()) {
            const auto at = std::find(std::begin(display_slot::kNames), std::end(display_slot::kNames), nbt::to_utf8(e.name()));
            const std::string of = string_of(e);
            if (at == std::end(display_slot::kNames) || !objective(of))
                ++left;
            else
                show(static_cast<u32>(at - std::begin(display_slot::kNames)), of);
        }
    each("Teams", [&](nbt::Tag e) {
        Team t;
        t.name = string_of(e.get("Name"));
        if (e.get("Name").type != nbt::kString || !component_of(e.get("DisplayName"), t.display_name) ||
            !component_of(e.get("MemberNamePrefix"), t.prefix) || !component_of(e.get("MemberNameSuffix"), t.suffix) ||
            !named(e.get("TeamColor"), kTeamColors, t.color) || !named(e.get("NameTagVisibility"), kVisibilities, t.name_tags) ||
            !named(e.get("DeathMessageVisibility"), kVisibilities, t.death_messages) ||
            !named(e.get("CollisionRule"), kCollisions, t.collision))
            return false;
        t.friendly_fire = bool_of(e.get("AllowFriendlyFire"), true);
        t.see_friendly_invisibles = bool_of(e.get("SeeFriendlyInvisibles"), true);
        const std::string name = t.name;
        if (!add_team(std::move(t))) return false;
        if (const nbt::Tag players = e.get("Players"); players.type == nbt::kList)
            for (const nbt::Tag p : players.elements())
                if (p.type == nbt::kString) join_team(nbt::to_utf8(p.str()), name);
        return true;
    });
    begun();
    return left;
}

// ---------------------------------------------------------------------------- the file

std::string scoreboard_file(const std::string& world_dir) { return world_dir + "/scoreboard.bin"; }

// One that is there and cannot be read - a later version's, one that names a block there is no more, a disk that fails - is
// somebody's all the same: it is moved aside, and nothing is written over it.
void load_scoreboard(const std::string& world_dir, Scoreboard& board, bool writes) {
    if (world_dir.empty()) return;
    const std::string path = scoreboard_file(world_dir);
    const base::File file = base::open_file(path.c_str(), base::kOpenRead);
    if (file == base::kNoFile && base::file_missing()) return;
    std::vector<u8> bytes;
    bool whole = false;
    if (file != base::kNoFile) {
        const i64 size = base::file_size(file);
        if (size > 0) bytes.resize(static_cast<usize>(size));
        whole = size > 0 && base::pread_all(file, bytes.data(), bytes.size(), 0);
        base::close_file(file);
    }
    if (whole && Scoreboard::Held(board).read(bytes)) return;
    if (!writes) {
        LOG_ERROR("%s is not a file this server reads: the scoreboard begins empty", path.c_str());
        return;
    }
    // (The first that was moved aside stays the first: a second one stands beside it.)
    const auto there = [](const std::string& name) {
        const base::File f = base::open_file(name.c_str(), base::kOpenRead);
        if (f == base::kNoFile) return !base::file_missing();
        base::close_file(f);
        return true;
    };
    std::string aside = path + ".unreadable";
    for (u32 n = 2; there(aside); ++n) aside = path + ".unreadable-" + std::to_string(n);
    if (base::replace_file(path.c_str(), aside.c_str()))
        LOG_ERROR("%s is not a file this server reads: it is %s now, and the scoreboard begins empty", path.c_str(),
                  aside.c_str());
    else
        LOG_ERROR("%s is not a file this server reads, and cannot be moved aside (%s): the scoreboard begins empty", path.c_str(),
                  base::file_error().c_str());
}

}  // namespace server
