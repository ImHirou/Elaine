// SPDX-License-Identifier: GPL-3.0-or-later
// The stages of `/execute` (ExecuteCommand): what each makes of who runs a line - another source, several, or none
// (server/commands/run.hpp). What `if` and `unless` ask is in server/commands/conditions.cpp.
//
// A stage is done for all the sources there are at once. Those whose answer lies in one dimension are asked about together, in
// the order they stand in, by one question to the game of it: a line of a pack is run for a hundred entities, and a question for
// each of them would be a hundred. Nothing a stage asks is changed by what the same stage does for another source, so nobody can
// tell - but for `summon`, which is done in the order of the sources where it is done.
#include <bit>
#include <utility>

#include "phys/mth.hpp"
#include "proto/gen/current.hpp"
#include "server/commands/run.hpp"
#include "server/dimensions.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/records/scores.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using cmd::Stage;
using proto::BlockPos;
using proto::floor_int;
using text::Text;
namespace entity_type = proto::gen::entity_type;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }
constexpr u32 bit(u32 dimension) { return 1u << dimension; }

// "@s", and nothing more is asked of who that is.
bool plainly_self(const cmd::Selector& s) {
    return s.current_entity && s.tests.empty() && s.scores.empty() && s.type == cmd::kNone && !s.has_distance && !s.has_level &&
           !s.has_rot_x && !s.has_rot_y && !s.has_delta[0] && !s.has_delta[1] && !s.has_delta[2];
}

// Those of `who` that `stays` says yes to, by their places.
template <class Runner, class F>
void keep_if(std::vector<Runner>& who, F&& stays) {
    usize kept = 0;
    for (usize k = 0; k < who.size(); ++k) {
        if (!stays(k)) continue;
        if (kept != k) who[kept] = std::move(who[k]);
        ++kept;
    }
    who.resize(kept);
}

}  // namespace

// ---------------------------------------------------------------------------- what an argument stands for

void Game::Run::position(Game& g, const cmd::Source& s, const cmd::Coordinates& c, double (&out)[3]) {
    if (!c.local) {
        out[0] = c.c[0].relative ? c.c[0].value + s.x : c.c[0].value;
        out[1] = c.c[1].relative ? c.c[1].value + s.y : c.c[1].value;
        out[2] = c.c[2].relative ? c.c[2].value + s.z : c.c[2].value;
        return;
    }
    const double y = s.from_eyes ? s.y + static_cast<double>(g.eyes_of(s)) : s.y;
    cmd::local_position({s.x, y, s.z}, s.yaw, s.pitch, c, out);
}

const char* Game::Run::not_loaded(Game& g, BlockPos at) {
    if (!g.world_.find(at.x >> 4, at.z >> 4)) return "argument.pos.unloaded";
    if (at.y < g.world_.min_y() || at.y > g.world_.max_y() || at.x < -30000000 || at.z < -30000000 || at.x >= 30000000 ||
        at.z >= 30000000)
        return "argument.pos.outofworld";
    return nullptr;
}

bool Game::Run::matches(Game& g, const cmd::BlockArg& filter, BlockPos at, world::BlockState state) {
    if (!filter.test(state)) return false;
    if (filter.nbt.empty()) return true;
    nbt::Doc want, has;
    base::ByteBuf saved;
    return g.save_block_entity(at.x, at.y, at.z, saved) == Saved::kOk &&
           want.parse(filter.nbt, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           has.parse({saved.data, saved.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           nbt::matches(want.root(), has.root(), true);
}

bool Game::Run::summon(Game& g, u32 type, std::string_view name, const double (&at)[3], nbt::Tag tag, u32& slot, Text& why) {
    const auto no = [&](Text what) {
        why = std::move(what);
        return false;
    };
    if (!world::summonable(type)) return no(tr("entity.not_summonable").arg(name));  // getSummonableEntityType
    // Level.isInSpawnableBounds(BlockPos.containing(x, y, z))
    const i32 bx = floor_int(at[0]), by = floor_int(at[1]), bz = floor_int(at[2]);
    if (by < -20000000 || by >= 20000000 || bx < -30000000 || bz < -30000000 || bx >= 30000000 || bz >= 30000000)
        return no(tr("commands.summon.invalidPosition"));
    // "if (level.getDifficulty() == PEACEFUL && !type.isAllowedInPeaceful()) throw ERROR_FAILED_PEACEFUL"
    if (!g.can_spawn(type)) return no(tr("commands.summon.failed.peaceful"));
    if (g.ents_.full()) return no(tr("commands.summon.failed"));
    if (tag) {  // the entity the tag describes, here
        std::string unknown;
        slot = g.summon_with_riders(type, at[0], at[1], at[2], tag, unknown);
        // "if (!level.tryAddFreshEntityWithPassengers(entity)) throw ERROR_DUPLICATE_UUID.create()"
        if (slot == kNone && unknown.empty()) return no(tr("commands.summon.failed.uuid"));
        if (slot == kNone) return no(Text::literal(unknown + " are not supported by this server yet"));
        return true;
    }
    slot = g.summon(type, at[0], at[1], at[2]);
    g.loaded_without_tag(slot);  // (SummonCommand.createEntity loads {id} all the same)
    g.finalize_spawn(slot);      // ...and Mob.finalizeSpawn, for one that no tag describes
    return true;
}

// ---------------------------------------------------------------------------- whom a selector names

// (`eyes`: worked out for all of them; it is one read of what they are.)
Game::Run::Whom Game::Run::whom_at(const Game& g, u32 row, u32 of) {
    const entity::Store& e = g.ents_;
    Whom w;
    w.entity = e.handle(row);
    w.uuid = e.uuid[row];
    w.x = e.x[row], w.y = e.y[row], w.z = e.z[row];
    w.yaw = e.yaw[row], w.pitch = e.pitch[row];
    w.eyes = g.size_of(row).eyes;
    w.of = of;
    w.game = static_cast<u8>(g.dimension_);
    w.player = row < g.players_.size();
    return w;
}

void Game::Run::whom(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out) {
    out.clear();
    const bool self = plainly_self(sel);
    for (u32 k = 0; k < who.size() && out.size() <= most; ++k) {
        const cmd::Source& s = who[k].source;
        if (LIKELY(self)) {
            if (UNLIKELY(g.elsewhere(s))) return whom_everywhere(sel, who, most, out);
            if (const u32 row = g.entity_of(s); row != kNone) out.push_back(whom_at(g, row, k));
            continue;
        }
        if (UNLIKELY(g.asks(sel, s, false, false) != 0)) return whom_everywhere(sel, who, most, out);
        g.select(sel, s, false, slots_);
        for (const u32 slot : slots_) out.push_back(whom_at(g, g.ents_.by_slot(slot), k));
    }
}

// ...where another dimension may have somebody for one of them. All of them anew: this game may have waited for the floor when
// the others have answered, and has whoever is here as they are then.
struct Game::Run::WhomThere {
    const cmd::Selector* sel;
    std::span<const Runner> who;
    std::vector<u32> of;  // the places of those that are asked for here
    std::vector<cmd::NamedList> named;
};
void Game::Run::whom_there(Game& g, WhomThere& ask) {
    ask.named.resize(ask.of.size());
    for (usize i = 0; i < ask.of.size(); ++i) g.name_here(*ask.sel, ask.who[ask.of[i]].source, false, ask.named[i], false);
}
void Game::Run::whom_everywhere(const cmd::Selector& sel, std::span<const Runner> who, usize most, std::vector<Whom>& out) {
    out.clear();
    WhomThere there[kDimensionCount];
    u32 any = 0, hang = 0;
    for (u32 k = 0; k < who.size(); ++k) {
        const u32 ask = g.asks(sel, who[k].source, false, false);
        any |= ask;
        for (u32 d = 0; d < kDimensionCount; ++d)
            if (ask & bit(d)) there[d].of.push_back(k);
    }
    for (u32 d = 0; d < kDimensionCount; ++d)
        if ((any & bit(d)) && g.game_stands(d)) hang |= bit(owner_of_dimension(d));
    if (std::popcount(any) > 1) g.floor_.reach_all(any << owner_of_dimension(0), hang);
    for (u32 d = 0; d < kDimensionCount; ++d) {
        if (!(any & bit(d))) continue;
        there[d].sel = &sel, there[d].who = who;
        g.have(d, &whom_there, there[d]);
    }
    usize at[kDimensionCount] = {};
    cmd::NamedList all, mine;
    for (u32 k = 0; k < who.size() && out.size() <= most; ++k) {
        const cmd::Source& s = who[k].source;
        all.all.clear();
        g.name_here(sel, s, false, mine, false);
        for (u32 d = 0; d < kDimensionCount; ++d) {  // MinecraftServer.getAllLevels
            std::vector<cmd::Named>* from = d == g.dimension_ ? &mine.all : nullptr;
            if (at[d] < there[d].of.size() && there[d].of[at[d]] == k) {
                if (at[d] < there[d].named.size()) from = &there[d].named[at[d]].all;
                ++at[d];
            }
            if (!from) continue;
            for (cmd::Named& n : *from) all.all.push_back(std::move(n));
        }
        g.choose(sel, s, false, all);
        for (const cmd::Named& n : all.all)
            out.push_back({n.entity, n.uuid, n.x, n.y, n.z, n.yaw, n.pitch, n.eyes, k, n.game, n.player});
    }
}

bool Game::Run::anybody(const cmd::Selector& sel, const Runner& who) {
    const cmd::Source& s = who.source;
    if (LIKELY(!sel.current_entity || !g.elsewhere(s))) {
        g.select(sel, s, false, slots_, false, true);
        if (!slots_.empty()) return true;
        if (LIKELY(g.asks(sel, s, false, false) == 0)) return false;
    }
    std::vector<Whom> found;
    whom_everywhere(sel, {&who, 1}, 1, found);
    return !found.empty();
}

// ---------------------------------------------------------------------------- `on`

// createRelationOperations: whose it is, who leads it... - of whoever runs the line, asked where that one is. Whom a UUID means
// alone is looked for in every level (EntityReference.getEntity: "level.getEntityInAnyDimension").
struct Game::Run::RelatedThere {
    cmd::Relation how;
    std::span<const Runner> who;
    u32 first;  // of the first of them
    std::vector<Whom>* out;
    struct Away {
        Uuid uuid;
        usize at;  // where it belongs in `out`
        u32 of;
        bool living;  // getLivingEntity
    };
    std::vector<Away> away;
};
void Game::Run::related_there(Game& g, RelatedThere& ask) {
    using cmd::Relation;
    const entity::Store& e = g.ents_;
    for (u32 k = 0; k < ask.who.size(); ++k) {
        const u32 row = g.entity_of(ask.who[k].source), of = ask.first + k;
        if (row == kNone) continue;
        const u32 slot = e.slot[row], type = e.type[row];
        const bool player = row < g.players_.size();
        const auto add = [&](u32 other) {
            if (other != kNone) ask.out->push_back(whom_at(g, other, of));
        };
        // EntityReference.getEntity, getLivingEntity
        const auto refer = [&](const entity::Ref& who, bool living) {
            if (!who.some) return;
            entity::Ref ref = who;
            const u32 other = g.referred(ref);
            if (other == kNone)
                ask.away.push_back({who.id, ask.out->size(), of, living});
            else if (!living || g.living(other))
                add(other);
        };
        ai::Mind* const mind = player ? nullptr : g.mind_of(slot);
        switch (ask.how) {
            case Relation::kOwner: refer(player ? entity::Ref{} : g.owner_ref(row), true); break;
            case Relation::kLeasher:
                if (const entity::Lead* const lead = e.leads.find(slot)) {
                    if (lead->at == entity::Lead::kHeld)
                        add(g.in_level(e.resolve(lead->holder)));
                    else if (lead->at == entity::Lead::kAway)
                        ask.away.push_back({lead->who, ask.out->size(), of, false});
                }
                break;
            case Relation::kTarget:
                if (mind) add(g.target_of(row, *mind));
                break;
            case Relation::kAttacker:
                if (g.living(row)) add(g.last_hurt_by_mob(row));
                break;
            case Relation::kVehicle: add(g.vehicle_of(row)); break;
            case Relation::kController: add(g.controlling_passenger(row)); break;
            case Relation::kPassengers:
                for (const u32 on : e.riding.passengers(slot)) add(e.by_slot(on));
                break;
            case Relation::kOrigin:  // TraceableEntity, of each class
                if (g.is_shot(slot)) {
                    const Shot& shot = g.shots_[slot];
                    refer({shot.owner_uuid, e.shot_owner(row), shot.has_owner}, false);
                } else if (type == entity_type::kItem) {
                    if (slot < g.item_of_slot_.size() && g.item_of_slot_[slot] != kNone) {
                        const Uuid thrower = g.item_thrower_[g.item_of_slot_[slot]];
                        refer({thrower, 0, !(thrower == Uuid{})}, false);
                    }
                } else if (type == entity_type::kTnt) {
                    if (const entity::Ref* const lit = g.tnt_lit_.find(slot)) refer(*lit, true);
                } else if (type == entity_type::kVex) {
                    refer(g.owner_ref(row), true);
                } else if (type == entity_type::kEvokerFangs) {
                    if (const Fangs* const fangs = g.fangs_.find(slot)) refer(fangs->owner, true);
                } else if (g.is_cloud(slot)) {
                    refer(g.clouds_[g.cloud_of_slot_[slot]].owner, true);
                }
                break;
        }
    }
}
struct Game::Run::FoundThere {
    Uuid uuid;
    bool living;
    u32 of;
    bool found = false;
    Whom who{};
};
void Game::Run::find_there(Game& g, FoundThere& ask) {
    const u32 row = g.entity_with(ask.uuid);
    if (row == kNone || (ask.living && !g.living(row))) return;
    ask.found = true;
    ask.who = whom_at(g, row, ask.of);
}
void Game::Run::related(cmd::Relation how, std::span<const Runner> who, std::vector<Whom>& out) {
    out.clear();
    for (u32 k = 0, end; k < who.size(); k = end) {
        end = k + 1;
        if (who[k].source.entity == 0) continue;
        const u32 d = entity::handle_dimension(who[k].source.entity);
        while (end < who.size() && who[end].source.entity != 0 && entity::handle_dimension(who[end].source.entity) == d) ++end;
        RelatedThere ask{how, who.subspan(k, end - k), k, &out, {}};
        g.have(d, &related_there, ask);
        // (From the last on: a place in `out` holds until something is put in before it.)
        for (usize i = ask.away.size(); i-- > 0;) {
            const RelatedThere::Away& a = ask.away[i];
            FoundThere there{a.uuid, a.living, a.of};
            const Roster::Row* const online = g.others_.who(a.uuid);
            for (u32 o = 0; o < kDimensionCount && !there.found; ++o) {
                if (o == d || (online && o != online->dimension) || !g.there_.has(o)) continue;
                if (o != g.dimension_ && !g.floor_.is_there(owner_of_dimension(o))) continue;
                if (!online && o != g.dimension_ && g.box_.held_by(owner_of_dimension(o)) == 0) continue;
                g.have(o, &find_there, there);
            }
            if (there.found) out.insert(out.begin() + static_cast<std::ptrdiff_t>(a.at), there.who);
        }
    }
}

// ---------------------------------------------------------------------------- what becomes of a source

void Game::Run::anchored(const cmd::Source& s, double (&out)[3]) {
    out[0] = s.x, out[1] = s.y, out[2] = s.z;
    if (s.from_eyes) out[1] = out[1] + static_cast<double>(g.eyes_of(s));
}
void Game::Run::face(cmd::Source& s, const double (&from)[3], double x, double y, double z) {
    const auto [yaw, pitch] = phys::turned_along(x - from[0], y - from[1], z - from[2]);
    s.yaw = yaw, s.pitch = pitch;
}
void Game::Run::with_entity(cmd::Source& s, const Whom& w) {
    s.entity = w.entity;
    s.uuid = w.uuid;
    s.is_player = w.player;
    if (!s.name.empty()) s.name.clear();  // (it is called what its entity is, from here on)
}
void Game::Run::become(Stage stage, cmd::Source& s, const Whom& w, bool eyes) {
    switch (stage) {
        case Stage::kAt:  // withLevel(entity.level()).withPosition(entity.position()).withRotation(entity.getRotationVector())
            s.dimension = w.game;
            s.x = w.x, s.y = w.y, s.z = w.z;
            s.yaw = w.yaw, s.pitch = w.pitch;
            break;
        case Stage::kPositionedAs: s.x = w.x, s.y = w.y, s.z = w.z; break;
        case Stage::kRotatedAs: s.yaw = w.yaw, s.pitch = w.pitch; break;
        case Stage::kFacingEntity: {
            double from[3];
            anchored(s, from);
            face(s, from, w.x, eyes ? w.y + static_cast<double>(w.eyes) : w.y, w.z);
            break;
        }
        default: with_entity(s, w); break;  // kAs, kOn
    }
}

// ---------------------------------------------------------------------------- what is asked of a level, or done in it

struct Game::Run::Asked {
    const KeptLine::Part* part;
    LineName line;  // ...and which part of which line that is: another game has its own of it
    u32 stage;
    const Game* asks;
    std::span<Runner> who;
    Answer* answers;
    Text* why;
    i32 count;
};
void Game::Run::ask_there(Game& g, Asked& ask) {
    const KeptLine::Part* part = ask.part;
    KeptLines::Line own;
    if (UNLIKELY(&g != ask.asks)) {  // (a value may hold a stack, whose components are a thread's: item::Patches)
        own = g.run_->lines.find(ask.line);
        if (!own || ask.stage > own->parts.size()) return;
        part = ask.stage < own->parts.size() ? &own->parts[ask.stage] : &own->last;
    }
    for (usize k = 0; k < ask.who.size(); ++k) ask.answers[k] = here(g, *part, ask.who[k].source, ask.why, ask.count);
}
void Game::Run::ask_levels(const KeptLines::Line& line, u32 stage, std::span<Runner> who, Text* why, i32* count) {
    answers_.assign(who.size(), Answer::kWrong);
    const KeptLine::Part& part = stage < line->parts.size() ? line->parts[stage] : line->last;
    for (usize k = 0, end; k < who.size(); k = end) {
        const u32 d = who[k].source.dimension;
        for (end = k + 1; end < who.size() && who[end].source.dimension == d;) ++end;
        Asked ask{&part, line->name, stage, &g, who.subspan(k, end - k), answers_.data() + k, why, 0};
        if (UNLIKELY(!g.have(d, &ask_there, ask)) && why)
            *why = Text::literal("That dimension does not tick: nothing is known of it");
        if (count) *count = ask.count;
    }
}

// ---------------------------------------------------------------------------- a stage

bool Game::Run::modify(const KeptLines::Line& line, u32 stage, std::vector<Runner>& who, const Runner& original, bool forked,
                       usize most) {
    const KeptLine::Part& part = line->parts[stage];
    if (who.empty()) return true;
    // "forkedMode ? Collections.emptyList() : throw": of one that is wrong nothing is left - or of the line, where it is alone.
    bool over = false;
    const auto no = [&](const cmd::Source& s, const Text& why) {
        if (!forked) wrong(s, why, false), over = true;
        return false;
    };
    switch (part.stage) {
        case Stage::kAs:
        case Stage::kAt:
        case Stage::kPositionedAs:
        case Stage::kRotatedAs:
        case Stage::kFacingEntity:
        case Stage::kOn: {
            if (part.stage == Stage::kOn)
                related(static_cast<cmd::Relation>(part.which), who, found_);
            else
                whom(part.v[0]->selector, who, most, found_);
            const bool eyes = part.stage == Stage::kFacingEntity && part.v[1]->flag;
            bool each = found_.size() == who.size();  // of every one of them one: they are changed where they stand
            for (u32 k = 0; k < found_.size() && each; ++k) each = found_[k].of == k;
            if (each) {
                for (const Whom& w : found_) become(part.stage, who[w.of].source, w, eyes);
                break;
            }
            next_.clear();
            next_.reserve(found_.size());
            for (const Whom& w : found_) {
                next_.push_back(who[w.of]);
                become(part.stage, next_.back().source, w, eyes);
            }
            who.swap(next_);
            next_.clear();
            break;
        }
        case Stage::kPositioned:
            for (Runner& r : who) {
                double at[3];
                position(g, r.source, part.v[0]->coords, at);
                r.source.x = at[0], r.source.y = at[1], r.source.z = at[2];
                r.source.from_eyes = false;  // withAnchor(EntityAnchorArgument.Anchor.FEET)
            }
            break;
        case Stage::kRotated: {
            const cmd::Coordinate &yaw = part.v[0]->coords.c[0], &pitch = part.v[0]->coords.c[1];
            for (Runner& r : who) {
                cmd::Source& s = r.source;
                s.yaw = static_cast<float>(yaw.relative ? yaw.value + static_cast<double>(s.yaw) : yaw.value);
                s.pitch = static_cast<float>(pitch.relative ? pitch.value + static_cast<double>(s.pitch) : pitch.value);
            }
            break;
        }
        case Stage::kFacing:
            for (Runner& r : who) {
                double at[3], from[3];
                position(g, r.source, part.v[0]->coords, at);
                anchored(r.source, from);
                face(r.source, from, at[0], at[1], at[2]);
            }
            break;
        case Stage::kAlign: {  // Vec3.align
            const i32 axes = part.v[0]->integer;
            for (Runner& r : who) {
                cmd::Source& s = r.source;
                if (axes & 1) s.x = floor_int(s.x);
                if (axes & 2) s.y = floor_int(s.y);
                if (axes & 4) s.z = floor_int(s.z);
            }
            break;
        }
        case Stage::kAnchored:
            for (Runner& r : who) r.source.from_eyes = part.v[0]->flag;
            break;
        case Stage::kIn: {
            // DimensionArgument.getDimension: "Unknown dimension '%s'", when the line runs.
            const std::string& name = part.v[0]->text;
            const u32 to = g.there_.named(name);
            if (to == kDimensionCount) {
                no(who[0].source, tr("argument.dimension.invalid").arg(name));
                who.clear();
                break;
            }
            for (Runner& r : who) {
                // CommandSourceStack.withLevel: the same level is no change; another moves where "~" is by what a
                // block of the one is across in the other (DimensionType.getTeleportationScale), and not its height.
                cmd::Source& s = r.source;
                if (to == s.dimension) continue;
                const double scale =
                    type_of(kDimensions[s.dimension]).coordinate_scale / type_of(kDimensions[to]).coordinate_scale;
                s.x *= scale;
                s.z *= scale;
                s.dimension = static_cast<u8>(to);
            }
            break;
        }
        case Stage::kPositionedOver:
        case Stage::kSummon: {
            Text why;
            ask_levels(line, stage, who, forked ? nullptr : &why);
            keep_if(who, [&](usize k) { return answers_[k] == Answer::kYes || no(who[k].source, why); });
            break;
        }
        case Stage::kStoreScore: {
            // "getNamesWithDefaultWildcard(c, "targets"), getObjective(c, "objective")", in this order
            const std::string& name = part.v[1]->text;
            const bool there = Scoreboard::Held(g.scoreboard()).objective(name) != nullptr;
            keep_if(who, [&](usize k) {
                Queue::Callback store = queue.writes();
                Write& w = store->write;
                w.kind = Write::kScores;
                w.result = part.wanted;
                w.quiet = who[k].source.silent;
                w.words = name;
                w.ends.push_back(static_cast<u32>(name.size()));
                if (const Text* const why = score_names(*part.v[0], who[k].source, true, false, w.words, w.ends))
                    return no(who[k].source, *why);
                if (!there) return no(who[k].source, tr("arguments.objective.notFound").arg(name));
                if (UNLIKELY(names_held_ + w.words.size() > kMostNames))
                    return no(who[k].source, Text::literal("That is more scores than one line may write to here"));
                w.held = &names_held_;
                names_held_ += w.words.size();
                who[k].told = queue.both(who[k].told, store);
                return true;
            });
            break;
        }
        case Stage::kStoreBar: {
            const std::string& id = part.v[0]->text;
            if (!g.custom_bars_.find(id)) {  // BossBarCommands.getBossBar
                no(who[0].source, tr("commands.bossbar.unknown").arg(id));
                who.clear();
                break;
            }
            for (Runner& r : who) {
                Queue::Callback store = queue.writes();
                Write& w = store->write;
                w.kind = Write::kBar;
                w.result = part.wanted;
                w.line = line, w.part = &part;
                r.told = queue.both(r.told, store);
            }
            break;
        }
        case Stage::kStoreData:
            keep_if(who, [&](usize k) {
                Queue::Callback store = queue.writes();
                Write& w = store->write;
                w.kind = Write::kData;
                w.result = part.wanted;
                w.line = line, w.part = &part;
                if (const Text* const why = target_of(*part.v[0], who[k], w.target, w.game, w.who))
                    return no(who[k].source, *why);
                who[k].told = queue.both(who[k].told, store);
                return true;
            });
            break;
        default: filter(line, stage, who); break;
    }
    if (over) return false;
    // "(nextSources.size() + newSources.size()) < forkLimit": said by who began the line, unless it has forked
    if (UNLIKELY(who.size() >= most)) {
        wrong(original.source, tr("command.forkLimit").arg(g.max_command_forks_), forked);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------- `store`

const Text* Game::Run::score_names(const cmd::Value& v, const cmd::Source& who, bool wildcard, bool one, std::string& words,
                                   std::vector<u32>& ends) {
    static const Text kNobody = tr("argument.entity.notfound.entity"), kNoScores = tr("argument.scoreHolder.empty");
    const usize before = ends.size();
    const auto add = [&](std::string_view name) {
        words += name;
        ends.push_back(static_cast<u32>(words.size()));
    };
    const cmd::Selector& sel = v.selector;
    // "@s": who that is its source says, wherever it is
    if (sel.current_entity && plainly_self(sel)) {
        if (who.entity == 0) return &kNobody;
        char uuid[36];
        if (!who.is_player) return add(text::uuid_letters(who.uuid, uuid)), nullptr;
        if (const u32 row = g.player_of(who); LIKELY(row != kNone)) return add(g.players_[row].name), nullptr;
        const Roster::Row* const away = g.others_.who(who.uuid);
        return away ? (add(away->name), nullptr) : &kNobody;
    }
    if (UNLIKELY(v.text == "*")) {
        if (wildcard) {
            const std::vector<std::string> all = Scoreboard::Held(g.scoreboard()).tracked();
            for (const std::string& name : all) add(name);
        }
        return ends.size() == before ? &kNoScores : nullptr;
    }
    if (sel.by_name) {
        // "getPlayerList().getPlayerByName(text)", whatever the case: whoever is online, in whichever dimension
        if (LIKELY(g.nobody_called(sel.name))) return add(v.text), nullptr;
        g.select(sel, who, false, slots_);
        if (!slots_.empty()) return add(g.players_[g.ents_.by_slot(slots_[0])].name), nullptr;
        const std::string* away = nullptr;
        g.others_.each([&](const Roster::Row& row) {
            if (!away && same_name(row.name, sel.name)) away = &row.name;
        });
        return add(away ? *away : v.text), nullptr;
    }
    if (!sel.uses_selector && !sel.by_uuid) return add(v.text), nullptr;  // "#anything"
    const Runner runs{who, {}};
    whom(sel, {&runs, 1}, queue.kMostQueued, found_);
    for (const Whom& w : found_) {
        char uuid[36];
        const u32 row = w.player ? g.ents_.resolve(w.entity) : kNone;
        const Roster::Row* const away = w.player && row == kNone ? g.others_.who(w.uuid) : nullptr;
        add(row != kNone ? std::string_view(g.players_[row].name)
            : away       ? std::string_view(away->name)
                         : text::uuid_letters(w.uuid, uuid));
        if (one) break;
    }
    if (ends.size() != before) return nullptr;
    if (sel.by_uuid) return add(v.text), nullptr;
    return &kNobody;
}

const Text* Game::Run::target_of(const cmd::Value& v, const Runner& who, DataTarget& target, u8& game, Uuid& entity) {
    static const Text kNobody = tr("argument.entity.notfound.entity"), kMany = tr("argument.entity.toomany"),
                      kUnloaded = tr("argument.pos.unloaded"), kOutside = tr("argument.pos.outofworld"),
                      kNotOne = tr("commands.data.block.invalid"),
                      kStands = Text::literal("That dimension does not tick: nothing is known of it");
    switch (v.type) {
        case cmd::Type::kBlockPos: {  // BlockDataAccessor.PROVIDER
            double at[3];
            position(g, who.source, v.coords, at);
            target.kind = DataTarget::kBlock;
            target.pos = {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
            game = who.source.dimension;
            struct Is {
                BlockPos pos;
                const Text* why;
            } is{target.pos, &kStands};
            g.have(
                game,
                +[](Game& there, Is& what) {
                    const char* const no = not_loaded(there, what.pos);
                    what.why = no ? (std::string_view(no) == "argument.pos.unloaded" ? &kUnloaded : &kOutside)
                               : there.world_.block_entity(what.pos.x, what.pos.y, what.pos.z) ? nullptr
                                                                                               : &kNotOne;
                },
                is);
            return is.why;
        }
        case cmd::Type::kEntity: {  // EntityDataAccessor.PROVIDER: EntityArgument.getEntity
            whom(v.selector, {&who, 1}, 1, found_);
            if (found_.empty()) return &kNobody;
            if (found_.size() > 1) return &kMany;
            target.kind = DataTarget::kEntity;
            target.slot = static_cast<u32>(found_[0].entity & entity::kMaxEntities);
            game = found_[0].game;
            entity = found_[0].uuid;
            return nullptr;
        }
        default:
            target.kind = DataTarget::kStorage;
            target.storage = v.text;
            game = static_cast<u8>(g.dimension_);
            return nullptr;
    }
}

}  // namespace server
