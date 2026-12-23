// SPDX-License-Identifier: GPL-3.0-or-later
// The evoker (net.minecraft.world.entity.monster.illager.Evoker, 26.3) and what every illager that casts spells is
// (SpellcasterIllager: server/mobs/spells.hpp), each function named for the method it follows:
//   SpellcasterIllager.customServerAiStep    the time of a spell runs
//   SpellcasterCastingSpellGoal              ...and while it does its mob stands, and looks at whom it casts at
//   SpellcasterUseSpellGoal                  a spell: at the tenth look after it began it is done
//   Evoker.EvokerSummonSpellGoal             three vexes, the likelier the fewer there are about
//   Evoker.EvokerAttackSpellGoal             fangs out of the ground: two rings around itself, or a line to whom it is after
//   Evoker.EvokerWololoSpellGoal             of one that is after nobody: a blue sheep is a red one
//   Evoker.considersEntityAsAlly             the vexes of its side are of its side
// Its goals are rows (tools/mcgen/mobs/illagers.py). The fangs: evoker_fangs.cpp; the vex: mob_vex.cpp; what it is for being a
// raider: raids.cpp, goals_raid.cpp. The totem it leaves is its loot table's.
//
// Its arms, and the sparks over them, are its client's (getArmPose, tick), by the spell it is shown to cast.
#include <cmath>

#include "ai/control.hpp"
#include "server/mobs/spells.hpp"
#include "server/records/teams.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace sound = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr float kDegrees = 57.295776f;  // (float) (180.0 / Math.PI)
constexpr u8 kBlue = 11, kRed = 14;     // DyeColor.BLUE, RED: their ids

}  // namespace

// ---------------------------------------------------------------------------- one that casts spells

void Spellcaster::show(Game& g, u32 row, IllagerSpell spell) {
    g.ents_.set_shown(row, ed::spellcaster_illager::kSpellCasting, static_cast<i64>(spell));
}

void Spellcaster::play(Game& g, u32 row, u32 which) {
    if (g.silent(row)) return;
    g.play_sound(which, gp::kEntity[g.ents_.type[row]].sound_source, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], 1.0f, 1.0f);
}

// "if (spellCastingTickCount > 0) --spellCastingTickCount"
void Spellcaster::step(T& t) {
    SpellcasterOwn& o = own<SpellcasterOwn>(t.mind, mobs::kClassSpellcasterIllager);
    if (UNLIKELY(o.casts_for > 0)) --o.casts_for;
}

void Spellcaster::loaded(Game&, u32, ai::Mind& m, const nbt::Tag& tag) {
    own<SpellcasterOwn>(m, mobs::kClassSpellcasterIllager).casts_for = int_or(tag, "SpellTicks", 0);
}

void Spellcaster::write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
    const i32 ticks = own<SpellcasterOwn>(m, mobs::kClassSpellcasterIllager).casts_for;
    if (all || ticks != 0) w.put_int("SpellTicks", ticks);
}

// ---- SpellcasterCastingSpellGoal

bool Spellcaster::casting_can_use(T& t, const Row&, void*) { return casts(t.mind); }

// "navigation.stop()": its own - not that of what it sits on.
void Spellcaster::casting_start(T& t, const Row&, void*) { ai::nav_stop(t.mind.nav, t.env.pool); }

void Spellcaster::casting_stop(T& t, const Row&, void*) { show(t.g, t.row, IllagerSpell::kNone); }

void Spellcaster::casting_tick(T& t, const Row&, void*) {
    if (const u32 target = t.g.target_of(t.row, t.mind); target != kNone) look_at(t, target);
}

void Spellcaster::look_at(T& t, u32 at) {
    const Game& g = t.g;
    const double eyes = at < g.players_.size() ? g.eye_y(at) : g.ents_.y[at] + static_cast<double>(g.size_of(at).eyes);
    ai::set_look_at(t.mind, g.ents_.x[at], eyes, g.ents_.z[at], static_cast<float>(t.self.max_head_y),
                    static_cast<float>(t.self.max_head_x));
}

// ---- SpellcasterUseSpellGoal

bool Spellcaster::spell_can_continue(T& t, const Row&, void* state) {
    return static_cast<const SpellState*>(state)->warmup > 0 && t.g.target_of(t.row, t.mind) != kNone;
}

void Spellcaster::begin(T& t, SpellState& s, const Spell& spell) {
    s.warmup = ai::reduced_tick_delay(spell.warmup);  // adjustedTickDelay, of a goal that is ticked with every other tick
    own<SpellcasterOwn>(t.mind, mobs::kClassSpellcasterIllager).casts_for = spell.casting;
    s.next_attack = java_add(t.g.tick_count(t.row), spell.interval);
    play(t.g, t.row, spell.prepare_sound);
    show(t.g, t.row, spell.id);
}

void Spellcaster::cast(T& t, const Spell& spell) {
    if (LIKELY(t.row != kNone)) play(t.g, t.row, spell.cast_sound);
}

constinit const ClassHooks kHooksSpellcasterIllager = {
    .step = Spellcaster::step, .loaded = Spellcaster::loaded, .write = Spellcaster::write};
constinit const GoalOps kGoalOpsSpellcasterCastingSpell = {.can_use = Spellcaster::casting_can_use,
                                                           .start = Spellcaster::casting_start,
                                                           .stop = Spellcaster::casting_stop,
                                                           .tick = Spellcaster::casting_tick};

// ---------------------------------------------------------------------------- the evoker

struct Evoker;
template <>
struct ClassCode<Evoker> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static constexpr Spell kSummon{IllagerSpell::kSummonVex,     20, 100, 340, sound::kEntityEvokerPrepareSummon,
                                   sound::kEntityEvokerCastSpell};
    static constexpr Spell kFangs{IllagerSpell::kFangs,         20, 40, 100, sound::kEntityEvokerPrepareAttack,
                                  sound::kEntityEvokerCastSpell};
    static constexpr Spell kWololo{IllagerSpell::kWololo,        40, 60, 140, sound::kEntityEvokerPrepareWololo,
                                   sound::kEntityEvokerCastSpell};

    // considersEntityAsAlly: beside its team and its friends (AbstractIllager's, which Game::considers_ally asks behind this) a
    // vex whose root owner it is, or one it sides with ("super.considersEntityAsAlly(rootOwner)").
    static bool ally(Game& g, u32 row, u32 other) {
        if (LIKELY(g.ents_.type[other] != entity_type::kVex)) return false;
        const u32 root = g.root_owner(other);
        return root != kNone && (root == row || g.sides_with(row, root));
    }

    // "level.getEntitiesOfClass(<class>, area)", of a class that is one type: `f(row)` of each, which makes and removes nobody.
    template <class F>
    static void about(T& t, u32 type, const world::Aabb& area, F&& f) {
        Game& g = t.g;
        if (LIKELY(g.type_count(type) == 0)) return;
        const double reach = static_cast<double>(g.push_half_width_);
        g.push_grid_.for_each(g.push_cell_of(area.min[0] - reach), g.push_cell_of(area.min[2] - reach),
                              g.push_cell_of(area.max[0] + reach), g.push_cell_of(area.max[2] + reach), [&](u32 slot) {
                                  const u32 row = g.ents_.by_slot(slot);
                                  if (row == kNone || g.ents_.type[row] != type || !world::intersects(area, g.box_of(row)) ||
                                      !g.in_search(row, area))
                                      return;
                                  f(row);
                              });
    }
    static world::Aabb around(const T& t, double dx, double dy, double dz) {  // getBoundingBox().inflate(dx, dy, dz)
        return world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), dx, dy, dz);
    }

    // ---- EvokerCastingSpellGoal.tick: at whom it is after, or else at the sheep. (One that is gone it looks at no more: vanilla
    // keeps where it was.)
    static void casting_tick(T& t, const Row&, void*) {
        if (const u32 target = t.g.target_of(t.row, t.mind); target != kNone) return Spellcaster::look_at(t, target);
        const u64 sheep = own<EvokerOwn>(t.mind, mobs::kClassEvoker).sheep;
        if (const u32 at = sheep ? t.g.ents_.resolve(sheep) : kNone; at != kNone) Spellcaster::look_at(t, at);
    }

    // ---- EvokerSummonSpellGoal

    // "random.nextInt(8) + 1 > vexes", of those within sixteen blocks, seen or not
    static bool summon_can_use(T& t, const Row&, void* state) {
        if (!Spellcaster::spell_can_use(t, *static_cast<const SpellState*>(state))) return false;
        Game::Targeting how;
        how.range = 16.0, how.line_of_sight = false, how.test_invisible = false;
        u32 vexes = 0;
        about(t, entity_type::kVex, around(t, 16.0, 16.0, 16.0), [&](u32 row) { vexes += t.g.can_target(t, row, how); });
        return t.next_int(8) + 1 > vexes;
    }
    static void summon_start(T& t, const Row&, void* state) { Spellcaster::begin(t, *static_cast<SpellState*>(state), kSummon); }
    static void summon_tick(T& t, const Row&, void* state) {
        if (!Spellcaster::due(*static_cast<SpellState*>(state))) return;
        for (u32 i = 0; i < 3 && t.row != kNone; ++i) call_vex(t);
        Spellcaster::cast(t, kSummon);
    }
    // performSpellCasting, of one of the three: a block over it and up to two to each side, whatever is there - a vex goes
    // through.
    static void call_vex(T& t) {
        Game& g = t.g;
        BlockPos at = block_position(t.self);
        at.x = java_add(at.x, -2 + static_cast<i32>(t.next_int(5)));
        at.y = java_add(at.y, 1);
        at.z = java_add(at.z, -2 + static_cast<i32>(t.next_int(5)));
        if (!g.can_spawn(entity_type::kVex) || g.ents_.full()) return;  // ("EntityTypes.VEX.create(...)": null)
        // "vex.snapTo(pos, 0.0f, 0.0f)": in the middle of the block's floor
        const u32 slot = g.summon(entity_type::kVex, static_cast<double>(at.x) + 0.5, static_cast<double>(at.y),
                                  static_cast<double>(at.z) + 0.5);
        g.finalize_spawn(slot, nullptr, SpawnReason::kOther);
        t.row = g.ents_.by_slot(t.slot);
        ai::Mind* vex = g.ents_.by_slot(slot) != kNone ? g.mind_of(slot) : nullptr;
        if (vex && t.row != kNone) {
            // "setOwner(evoker); setBoundOrigin(pos); setLimitedLife(20 * (30 + random.nextInt(90)))"
            VexOwn& o = own<VexOwn>(*vex, mobs::kClassVex);
            o.owner = g.refer_to(t.row);
            o.bound = at, o.has_bound = true;
            o.life = 20 * (30 + static_cast<i32>(t.next_int(90))), o.limited = true;
            // "if (evokerTeam != null) scoreboard.addPlayerToTeam(vex.getScoreboardName(), evokerTeam)"
            if (const u32 team = g.team_of(t.row); UNLIKELY(team != 0))
                Game::Teams::join(g, g.ents_.by_slot(slot), std::string(g.team_name(team)));
        }
        g.game_event(events::kEntityPlace, at, t.row);
    }

    // ---- EvokerAttackSpellGoal

    static bool fangs_can_use(T& t, const Row&, void* state) {
        return Spellcaster::spell_can_use(t, *static_cast<const SpellState*>(state));
    }
    static void fangs_start(T& t, const Row&, void* state) { Spellcaster::begin(t, *static_cast<SpellState*>(state), kFangs); }
    // performSpellCasting: two rings about itself, or a line to whom it is after (fangs::laid)
    static void fangs_tick(T& t, const Row&, void* state) {
        if (!Spellcaster::due(*static_cast<SpellState*>(state))) return;
        const Game& g = t.g;
        if (const u32 target = g.target_of(t.row, t.mind); target != kNone) {
            const double from[3] = {t.self.x, t.self.y, t.self.z},
                         to[3] = {g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]};
            const double low = std::min(to[1], from[1]), high = std::max(to[1], from[1]) + 1.0;
            fangs::Place places[fangs::kMost];
            const u32 n = fangs::laid(from, to, places);
            for (u32 i = 0; i < n; ++i) create_fangs(t, places[i], low, high);
        }
        Spellcaster::cast(t, kFangs);
    }
    // createSpellEntity: down from a block over the higher of the two to a block under the lower, onto the first floor there is -
    // and onto what lies on it, a slab or a carpet. None: no fangs.
    static void create_fangs(T& t, const fangs::Place& to, double low, double high) {
        Game& g = t.g;
        if (t.row == kNone) return;
        BlockPos pos{floor_int(to.x), floor_int(high), floor_int(to.z)};
        const i32 last = std::max(java_sub(floor_int(low), 1), g.world_.min_y());  // (under the world there is no floor,
        pos.y = std::min(pos.y, java_add(g.world_.max_y(), 1));                    // nor over it)
        if (pos.y < last) return;
        for (;; --pos.y) {
            // "belowState.isFaceSturdy(level, below, Direction.UP)"
            if (g.face_sturdy_at({pos.x, pos.y - 1, pos.z}, world::kUp)) break;
            if (pos.y - 1 < last) return;
        }
        // "topOffset = level.getBlockState(pos).getCollisionShape(level, pos).max(Direction.Axis.Y)", where it has any
        double y = static_cast<double>(pos.y);
        if (const world::BlockState there = g.world_.block(pos.x, pos.y, pos.z); !world::is_air(there))
            if (double top; ai::collision_top(g.world_, pos.x, pos.y, pos.z, there, top)) y = top;
        g.cast_fangs(to.x, y, to.z, to.angle * kDegrees, to.delay, t.row);
        t.row = g.ents_.by_slot(t.slot);
        g.game_event(events::kEntityPlace, to.x, y, to.z, t.row);
    }

    // ---- EvokerWololoSpellGoal

    // Of one that is after nobody: any of the blue sheep it sees within sixteen blocks, and four up and down.
    static bool wololo_can_use(T& t, const Row&, void* state) {
        Game& g = t.g;
        if (g.target_of(t.row, t.mind) != kNone || !Spellcaster::ready(t, *static_cast<const SpellState*>(state))) return false;
        if (UNLIKELY(!g.mob_griefing_)) return false;  // "level.getGameRules().get(GameRules.MOB_GRIEFING)"
        Game::Targeting how;
        how.range = 16.0;
        const world::Aabb area = around(t, 16.0, 4.0, 16.0);
        const auto each_blue = [&](auto&& f) {
            about(t, entity_type::kSheep, area, [&](u32 row) {
                if (const entity::Cold* c = g.ents_.cold(row); c && (c->wool & 15) == kBlue && g.can_target(t, row, how)) f(row);
            });
        };
        u32 n = 0;
        each_blue([&](u32) { ++n; });
        if (LIKELY(n == 0)) return false;
        u32 left = t.next_int(n);  // "entities.get(random.nextInt(entities.size()))"
        each_blue([&](u32 row) {
            if (left-- == 0) own<EvokerOwn>(t.mind, mobs::kClassEvoker).sheep = g.ents_.handle(row);
        });
        return true;
    }
    // "getWololoTarget() != null && attackWarmupDelay > 0": whatever has become of the sheep
    static bool wololo_can_continue(T& t, const Row&, void* state) {
        return static_cast<const SpellState*>(state)->warmup > 0 && own<EvokerOwn>(t.mind, mobs::kClassEvoker).sheep != 0;
    }
    static void wololo_start(T& t, const Row&, void* state) { Spellcaster::begin(t, *static_cast<SpellState*>(state), kWololo); }
    static void wololo_stop(T& t, const Row&, void*) { own<EvokerOwn>(t.mind, mobs::kClassEvoker).sheep = 0; }
    static void wololo_tick(T& t, const Row&, void* state) {
        if (!Spellcaster::due(*static_cast<SpellState*>(state))) return;
        Game& g = t.g;
        const u64 sheep = own<EvokerOwn>(t.mind, mobs::kClassEvoker).sheep;
        if (const u32 row = sheep ? g.ents_.resolve(sheep) : kNone; row != kNone && g.alive(row)) {
            const entity::Cold* c = g.ents_.cold(row);
            g.set_wool(row, static_cast<u8>(((c ? c->wool : 0) & 0xF0) | kRed));  // Sheep.setColor
        }
        Spellcaster::cast(t, kWololo);
    }
};
using EvokerCode = ClassCode<Evoker>;

constinit const ClassHooks kHooksEvoker = {.ally = EvokerCode::ally};
constinit const GoalOps kGoalOpsEvokerCastingSpell = {.can_use = Spellcaster::casting_can_use,
                                                      .start = Spellcaster::casting_start,
                                                      .stop = Spellcaster::casting_stop,
                                                      .tick = EvokerCode::casting_tick};
constinit const GoalOps kGoalOpsEvokerSummonSpell = {.can_use = EvokerCode::summon_can_use,
                                                     .can_continue = Spellcaster::spell_can_continue,
                                                     .start = EvokerCode::summon_start,
                                                     .tick = EvokerCode::summon_tick,
                                                     .state_size = sizeof(SpellState)};
constinit const GoalOps kGoalOpsEvokerAttackSpell = {.can_use = EvokerCode::fangs_can_use,
                                                     .can_continue = Spellcaster::spell_can_continue,
                                                     .start = EvokerCode::fangs_start,
                                                     .tick = EvokerCode::fangs_tick,
                                                     .state_size = sizeof(SpellState)};
constinit const GoalOps kGoalOpsEvokerWololoSpell = {.can_use = EvokerCode::wololo_can_use,
                                                     .can_continue = EvokerCode::wololo_can_continue,
                                                     .start = EvokerCode::wololo_start,
                                                     .stop = EvokerCode::wololo_stop,
                                                     .tick = EvokerCode::wololo_tick,
                                                     .state_size = sizeof(SpellState)};

}  // namespace server
