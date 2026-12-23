// SPDX-License-Identifier: GPL-3.0-or-later
// The illusioner (net.minecraft.world.entity.monster.illager.Illusioner, 26.3), which nothing but a command or a spawner
// makes. What casting a spell is, is every such illager's (server/mobs/spells.hpp); each function is named for the method it
// follows:
//   Illusioner.IllusionerMirrorSpellGoal       it is invisible for a minute - and who looks at it sees four that are not there
//   Illusioner.IllusionerBlindnessSpellGoal    whom it is after is blind for twenty seconds: once, where the place is hard enough
//   Illusioner.finalizeSpawn                   a bow in its hand
//   Illusioner.performRangedAttack             a skeleton's shot, word for word (Game::ranged_attack)
//   RangedBowAttackGoal                        ...and a skeleton's goal (goals_attack.cpp)
// Its goals are rows (tools/mcgen/mobs/illagers.py). Where its images stand is its client's to draw (aiStep, getIllusionOffsets),
// and so are its arms.
#include "server/mobs/spells.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
namespace sound = proto::gen::sound;
namespace fx = proto::gen::effect;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr float kNormal = 2.0f;  // (float) Difficulty.NORMAL.ordinal()

struct BlindnessState {
    SpellState spell;
    u64 last_target;  // lastTargetId: whom it began with last (`named`)
};

}  // namespace

struct Illusioner;
template <>
struct ClassCode<Illusioner> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static constexpr Spell kMirror{IllagerSpell::kDisappear,         20, 20, 340, sound::kEntityIllusionerPrepareMirror,
                                   sound::kEntityIllusionerCastSpell};
    static constexpr Spell kBlindness{IllagerSpell::kBlindness,         20, 20, 180, sound::kEntityIllusionerPrepareBlindness,
                                      sound::kEntityIllusionerCastSpell};

    // "setItemSlot(EquipmentSlot.MAINHAND, new ItemStack(Items.BOW)); return super.finalizeSpawn(...)"
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        g.set_mob_item(g.ents_.by_slot(slot), item::equip::kMainhand, ItemStack(gen::item::kBow, 1));
        g.finalize_shared(slot, group, reason);
    }

    static void ranged(T& t, u32 target, float power) { t.g.ranged_attack(t, target, power); }

    // ---- IllusionerMirrorSpellGoal
    static bool mirror_can_use(T& t, const Row&, void* state) {
        return Spellcaster::spell_can_use(t, *static_cast<const SpellState*>(state)) &&
               !t.g.ents_.effects.has(t.slot, fx::kInvisibility);
    }
    static void mirror_start(T& t, const Row&, void* state) { Spellcaster::begin(t, *static_cast<SpellState*>(state), kMirror); }
    static void mirror_tick(T& t, const Row&, void* state) {
        if (!Spellcaster::due(*static_cast<SpellState*>(state))) return;
        t.g.add_own_effect(t.row, entity::Effect{1200, static_cast<u8>(fx::kInvisibility), 0});
        t.row = t.g.ents_.by_slot(t.slot);
        Spellcaster::cast(t, kMirror);
    }

    // ---- IllusionerBlindnessSpellGoal

    // Whom `lastTargetId` names. Vanilla keeps the entity's id: nobody else ever has it, and a player's stays theirs through a
    // death and through a change of dimension, until they leave. A handle is given up with the seat in a dimension; a player's
    // connection is what is theirs for as long as they are here. Of anybody else the handle: who crosses is a new entity there.
    static u64 named(const Game& g, u32 row) {
        if (row == kNone) return 0;
        if (row >= g.players_.size()) return g.ents_.handle(row);
        const Game::Player& p = g.players_[row];
        return u64{1} << 63 | static_cast<u64>(p.reactor & 0x7F) << 56 | static_cast<u64>(p.slot & 0xFFFFFF) << 32 | p.gen;
    }
    static bool blindness_can_use(T& t, const Row&, void* state) {
        const BlindnessState& s = *static_cast<const BlindnessState*>(state);
        if (!Spellcaster::spell_can_use(t, s.spell)) return false;
        const Game& g = t.g;
        if (named(g, g.target_of(t.row, t.mind)) == s.last_target) return false;
        return g.effective_difficulty({floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}) > kNormal;  // isHarderThan
    }
    static void blindness_start(T& t, const Row&, void* state) {
        BlindnessState& s = *static_cast<BlindnessState*>(state);
        Spellcaster::begin(t, s.spell, kBlindness);
        if (const u32 target = t.g.target_of(t.row, t.mind); target != kNone) s.last_target = named(t.g, target);
    }
    static void blindness_tick(T& t, const Row&, void* state) {
        if (!Spellcaster::due(static_cast<BlindnessState*>(state)->spell)) return;
        Game& g = t.g;
        if (const u32 target = g.target_of(t.row, t.mind); target != kNone)
            g.add_effect(target, entity::Effect{400, static_cast<u8>(fx::kBlindness), 0}, t.slot);
        t.row = g.ents_.by_slot(t.slot);
        Spellcaster::cast(t, kBlindness);
    }
};
using IllusionerCode = ClassCode<Illusioner>;

constinit const ClassHooks kHooksIllusioner = {.ranged = IllusionerCode::ranged, .finalize = IllusionerCode::finalize};
constinit const GoalOps kGoalOpsIllusionerMirrorSpell = {.can_use = IllusionerCode::mirror_can_use,
                                                         .can_continue = Spellcaster::spell_can_continue,
                                                         .start = IllusionerCode::mirror_start,
                                                         .tick = IllusionerCode::mirror_tick,
                                                         .state_size = sizeof(SpellState)};
// (Its state begins with a spell's.)
constinit const GoalOps kGoalOpsIllusionerBlindnessSpell = {.can_use = IllusionerCode::blindness_can_use,
                                                            .can_continue = Spellcaster::spell_can_continue,
                                                            .start = IllusionerCode::blindness_start,
                                                            .tick = IllusionerCode::blindness_tick,
                                                            .state_size = sizeof(BlindnessState)};

}  // namespace server
