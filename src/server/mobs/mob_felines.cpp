// SPDX-License-Identifier: GPL-3.0-or-later
// The cat and the ocelot (docs/conventions/mob-ai.md, "A class's hooks"; docs/conventions/taming.md), from the 26.3 jar, each
// function by the method it follows:
//   net.minecraft.world.entity.animal.feline: Cat, its CatTemptGoal, CatAvoidEntityGoal and CatRelaxOnOwnerGoal; Ocelot, its
//     OcelotTemptGoal and OcelotAvoidEntityGoal; CatSoundVariants.pickRandomSoundVariant
//   net.minecraft.world.entity.ai.goal: CatLieOnBlockGoal, CatSitOnBlockGoal, OcelotAttackGoal
//   net.minecraft.world.entity.variant: VariantUtils.selectVariantToSpawn, MoonBrightnessCheck, StructureCheck
//
// Whose a cat is, and that it sits, is tame.cpp's; what it is one of (its variant, its sound variant) entity/variants.hpp's; that
// it lies, that it is at ease, its collar and that an ocelot trusts are values by their number (Store::shown). A chest that a cat
// sits on does not open: Game::chest_blocked. Creepers and phantoms keep away from a cat by its type: their own goals.
//
// What is NOT here: how its client draws it lying down (updateLieDownAmount and the rest), and an ocelot's hearts and smoke,
// which its client makes of the event (spawnTrustingParticles).
#include <algorithm>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "entity/variant_choice.hpp"
#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "phys/mth.hpp"
#include "server/dimensions.hpp"
#include "server/items/loot.hpp"
#include "server/save/tag_values.hpp"
#include "world/block.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace cats = proto::gen::mobs::cats;
namespace cold = entity::cold;
namespace ed = proto::gen::entity_data;
namespace props = proto::gen::props;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kRed = 14;             // DEFAULT_COLLAR_COLOR: DyeColor.RED
constexpr double kStalks = 0.6;      // TEMPT_SPEED_MOD, CROUCH_SPEED_MOD: the modifier at which it goes on its belly
constexpr double kSprints = 1.33;    // SPRINT_SPEED_MOD
constexpr double kWalks = 0.8;       // WALK_SPEED_MOD
constexpr u32 kForgetsAfter = 2400;  // removeWhenFarAway: the ticks it stays for all the same
constexpr double kToBed = 1.100000023841858;

struct CatTemptState {
    TemptState tempt;
    u64 selected;  // selectedPlayer: whom it has taken to (an entity handle), and is not scared off by
};
// (`asked`: both goals ask for their way with every look, and where there is none - out of the bedroom, at the fence of a hen -
// each would be a search of all it can reach.)
struct CatRelaxState {
    u64 owner;    // ownerPlayer (an entity handle)
    BlockPos at;  // goalPos: the foot of the bed
    i32 on_bed;   // onBedTicks
    ai::NavAsked asked;
};
struct OcelotAttackState {
    u64 target;       // target (an entity handle)
    i32 attack_time;  // attackTime
    ai::NavAsked asked;
};

// Whether a goal of a kind runs now, of the goal selector.
bool runs(const ai::Mind& m, u8 kind) {
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
    for (u32 left = m.running[0]; left; left &= left - 1)
        if (mobs::kRows[type.goals + static_cast<u32>(std::countr_zero(left))].kind == kind) return true;
    return false;
}

// ---- what a cat lies and sits on: CatLieOnBlockGoal.isValidTarget, CatSitOnBlockGoal's, of the block alone.
bool lies_on(world::BlockState s) { return world::is(s, cats::kLieOn); }
bool sits_on(world::BlockState s) {
    if (!world::is(s, cats::kSitOn)) return false;
    const u32 off = s - world::block_info_of(s).first_state;
    // BLOCK_TYPE_VALIDATION: a furnace while it burns ("FurnaceBlock.LIT": true, false), a bed but for its head ("PART": head,
    // foot)
    // - and a chest that nobody has open, which is asked where it is (over_open_air).
    if (world::block_of(s) == world::block_of(gen::block::kFurnace)) return off / props::furnace::kLitStride % 2 == 0;
    if (world::is(s, cats::kBeds)) return world::property_value(s, "part") != 0;  // ("...hasProperty(BedBlock.PART)")
    return true;
}

}  // namespace

struct Feline;
template <>
struct ClassCode<Feline> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    // ---------------------------------------------------------------------------- what both of them do

    // reassessTameGoals, reassessTrustingGoals: the goal that keeps it away from players is taken off it - and stops, if it runs
    // -, and is given back to one that is nobody's, or trusts nobody.
    static void keep_away(Game& g, u32 row, bool on) {
        const u32 slot = g.ents_.slot[row];
        ai::Mind* m = g.mind_of(slot);
        if (!m) return;
        const u32 goal = away_goal(*m);
        if (m->running[0] >> goal & 1) {
            T t = g.tick_of(slot, row, *m, g.kind_of(slot, row));
            g.remove_goal(t, goal);
        }
        m->absent = on ? m->absent & ~(1u << goal) : m->absent | 1u << goal;
    }
    static u32 away_goal(const ai::Mind& m) {
        const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m.type]];
        DCHECK(type.late == 1);
        return type.goal_count - 1u;
    }
    // Its constructor: "reassessTameGoals()", "reassessTrustingGoals()" - of one that is nobody's yet.
    static void made(Game&, ai::Mind& m) { m.absent &= ~(1u << away_goal(m)); }

    // customServerAiStep: by how fast its MoveControl is told to go - stalking it crouches, and running it sprints, which adds to
    // its speed (setSprinting), in this very tick.
    static void step(T& t) {
        Game& g = t.g;
        const ai::Mind& m = t.way();
        const bool wanted = m.move_op == ai::kMoveTo;  // hasWanted
        const bool stalks = wanted && m.speed_modifier == kStalks, sprints = wanted && m.speed_modifier == kSprints;
        g.ents_.set_pose(t.row, stalks ? gen::pose::kCrouching : gen::pose::kStanding);
        if (LIKELY(sprints == sprinting(g, t.row))) return;
        g.set_sprinting(t.row, sprints);
        t.self.movement_speed = g.ents_.attrs.value(t.slot, entity::attr::kMovementSpeed);
    }
    static bool sprinting(const Game& g, u32 row) {
        return (g.ents_.shared_flags[row] >> entity::shared_flag::kSprinting & 1) != 0;
    }
    // isCrouching, isSprinting; isSteppingCarefully: "isCrouching() || super.isSteppingCarefully()"
    static void goes(const Game& g, u32 row, phys::Kind& kind) {
        kind.crouches = kind.steps_lightly = g.ents_.pose[row] == gen::pose::kCrouching;
        kind.sprints = sprinting(g, row);
    }

    // OcelotAttackGoal: on its belly up to four blocks from whom it is after, running from there on, and slow again within its
    // reach.
    static bool attack_can_use(T& t, const Row&, void* state) {
        const u32 target = t.g.target_of(t.row, t.mind);
        if (target == kNone) return false;
        static_cast<OcelotAttackState*>(state)->target = t.g.ents_.handle(target);
        return true;
    }
    static bool attack_can_continue(T& t, const Row& row, void* state) {
        const Game& g = t.g;
        const u32 target = g.ents_.resolve(static_cast<OcelotAttackState*>(state)->target);
        if (target == kNone || !g.alive(target)) return false;
        if (distance_sqr(t.self, g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]) > 225.0) return false;
        return !t.way().nav.done() || attack_can_use(t, row, state);
    }
    static void attack_stop(T& t, const Row&, void* state) {
        static_cast<OcelotAttackState*>(state)->target = 0;
        ai::nav_stop(t.way().nav, t.env.pool);
    }
    static void attack_tick(T& t, const Row&, void* state) {
        OcelotAttackState& s = *static_cast<OcelotAttackState*>(state);
        Game& g = t.g;
        const u32 target = g.ents_.resolve(s.target);
        if (target == kNone) return;  // (gone since the selector last asked)
        const double x = g.ents_.x[target], y = g.ents_.y[target], z = g.ents_.z[target];
        ai::set_look_at(t.mind, x, y + static_cast<double>(g.size_of(target).eyes), z, 30.0f, 30.0f);
        const double reach = static_cast<double>((t.self.width * 2.0f) * (t.self.width * 2.0f));
        const double far = distance_sqr(t.self, x, y, z);
        double speed = kWalks;
        if (far > reach && far < 16.0)
            speed = kSprints;
        else if (far < 225.0)
            speed = kStalks;
        ai::nav_move_to_entity_again(s.asked, t.way(), t.goer(), t.env, {floor_int(x), floor_int(y), floor_int(z)}, speed);
        s.attack_time = std::max(s.attack_time - 1, 0);
        if (far > reach || s.attack_time > 0) return;
        s.attack_time = 20;
        g.mob_attack(t, target);  // doHurtTarget
    }

    // ---------------------------------------------------------------------------- a cat: what is shown of it, and heard

    static bool lies(const Game& g, u32 row) { return g.ents_.shown(row, ed::cat::kIsLying) != 0; }
    static bool relaxed(const Game& g, u32 row) { return g.ents_.shown(row, ed::cat::kRelaxStateOne) != 0; }
    static void set_lying(Game& g, u32 row, bool on) { g.ents_.set_shown(row, ed::cat::kIsLying, on); }
    static void set_relaxed(Game& g, u32 row, bool on) { g.ents_.set_shown(row, ed::cat::kRelaxStateOne, on); }
    static u8 collar(const Game& g, u32 row) { return static_cast<u8>(g.ents_.shown(row, ed::cat::kCollarColor)); }

    // getSoundSet: its sound variant's, a young one's where it is young.
    static const cats::SoundSet& sounds(const Game& g, u32 row) {
        const entity::Cold* c = g.ents_.cold(row);
        const u32 variant = c && c->sound ? c->sound - 1u : entity::variants_of(entity_type::kCat).sound_standard;
        return cats::kSounds[std::min<usize>(variant, std::size(cats::kSounds) - 1)][c && c->age < 0];
    }
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32) {
        const cats::SoundSet& set = sounds(g, row);
        if (!g.is_tame(row)) return set.stray_ambient;
        if (g.in_love(row)) return set.purr;
        return g.random_int(4) == 0 ? set.purreow : set.ambient;
    }
    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32) {
        const cats::SoundSet& set = sounds(g, row);
        return death ? set.death : set.hurt;
    }
    // playEatingSound: "playSound(getSoundSet().eatSound().value(), 1.0f, 1.0f)"
    static void eats(Game& g, u32 row) { g.mob_play_sound(row, sounds(g, row).eat, 1.0f, 1.0f); }

    // tick, behind Mob's: while it is tempted it begs, every five seconds; and while it lies, or is about to, it purrs, four
    // times a second (handleLieDown).
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        const u64 ticks = g.tick_count_in_turn(slot);
        if (LIKELY(ticks % 5 != 0)) return false;
        if (UNLIKELY(ticks % 100 == 0) && runs(m, mobs::kGoalCatTempt) && !g.is_tame(row))
            g.mob_play_sound(row, sounds(g, row).beg_for_food, 1.0f, 1.0f);
        if (UNLIKELY(lies(g, row) || relaxed(g, row))) {
            const float up = g.random_float(), down = g.random_float();
            g.mob_play_sound(row, sounds(g, row).purr, 0.6f + 0.4f * (up - down), 1.0f);
        }
        return false;
    }

    // ---------------------------------------------------------------------------- a cat: whose it is, how it is made, its tag

    // setTame: "super.setTame(isTame, includeSideEffects); reassessTameGoals()"
    static void tamed(Game& g, u32 row, bool) { keep_away(g, row, !g.is_tame(row)); }
    // "!removeWhenFarAway(..)": "!isTame() && tickCount > 2400"
    static bool stays(const Game& g, u32 row, const ai::Mind&) {
        return g.is_tame(row) || g.tick_count(row) <= static_cast<i32>(kForgetsAfter);
    }

    // finalizeSpawn, behind AgeableMob's: "VariantUtils.selectVariantToSpawn(SpawnContext.create(level, blockPosition()),
    // CAT_VARIANT) .ifPresent(this::setVariant)" - of the variants whose conditions hold, one of those of the highest priority:
    // "all_black" in a witch's hut, else any, and that one among them only while the moon is full ("black", which has white paws,
    // is another) -, and a sound variant of all there are. (The one that a CatSpawner brings into a hut is made before it is put
    // there: SpawnGroup::asks_at.)
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        g.finalize_shared(slot, group, reason);
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone) return;
        const BlockPos at = group.asks_at({floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])});
        if (const entity::VariantChoice* const said = entity::variant_choice[entity::kCatVariants]; UNLIKELY(said != nullptr)) {
            const u32 variant = g.choose_variant(*said, at);
            if (variant != entity::VariantChoice::kNothing) g.set_variant(row, variant);
        } else {
            const bool bright = static_cast<double>(g.moon_brightness(at)) >= cats::kBrightMoon;
            const cats::Kinds& of = cats::kKinds[in_black_place(g, at)][bright];
            g.set_variant(row, of.ids[g.random_int(of.count)]);
        }
        g.set_sound_variant(row, g.random_entry(reg::cat_sound_variant::kRegistry));
    }
    // StructureCheck: "structureManager().getStructureWithPieceAt(pos, requiredStructures).isValid()"
    static bool in_black_place(const Game& g, BlockPos at) {
        const world::Chunk* c = g.world_.find(at.x >> 4, at.z >> 4);
        if (!c) return false;
        for (const world::StructureBox& box : world::boxes_of(*c))
            if (!box.whole() && base::among(cats::kBlackIn, box.structure()) &&
                box.contains(static_cast<u32>(at.x & 15), at.y, static_cast<u32>(at.z & 15)))
                return true;
        return false;
    }

    // canMate: "isTame() && partner instanceof Cat cat && cat.isTame() && super.canMate(partner)"
    static bool may_mate(const Game& g, u32 row, u32 partner) { return g.is_tame(row) && g.is_tame(partner); }
    // getBreedOffspring: the variant of one of the two; and of one that is somebody's a young one that is that one's too
    // (tame_offspring), with what the two collars' dyes make.
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
        const entity::Cold* c = g.ents_.cold(g.random_int(2) != 0 ? row : partner);
        young.variant = c ? c->variant : 0;
        if (young.tame) young.of_class[0] = 1 + g.mixed_dye(collar(g, row), collar(g, partner));
        return true;
    }
    static void born(Game& g, u32 row, const Game::Offspring& young) {
        if (young.of_class[0] > 0) g.ents_.set_shown(row, ed::cat::kCollarColor, young.of_class[0] - 1);
    }

    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        g.ents_.set_shown(row, ed::cat::kCollarColor, dye_or(tag, "CollarColor", kRed));
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        if (const u8 colour = collar(g, row); all || colour != kRed) w.put_byte("CollarColor", static_cast<i8>(colour));
    }

    // ---------------------------------------------------------------------------- a cat: a hand on it

    // InteractionResult.consumesAction
    static constexpr bool consumes(Game::Used used) { return used != Game::Used::kPass && used != Game::Used::kFail; }

    // mobInteract: of its owner a dye is a new collar and food heals it; what Animal's makes nothing of has it sit down, or get
    // up. A stray that is fed is somebody's one time in three - and stays about, whatever comes of it (setPersistenceRequired).
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Game::Player& p = g.players_[pi];
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        const u32 slot = g.ents_.slot[row];
        const bool food = !held.empty() && is_food(mobs::kMobs[mobs::kMobOf[entity_type::kCat]], held.item());
        const auto stays_for_good = [&] {
            if (const u32 now = g.ents_.by_slot(slot); now != kNone) g.ents_.make_cold(now).bits |= cold::kPersistent;
        };
        if (g.is_tame(row)) {
            if (g.owned_by(row, pi)) {
                if (!held.empty() && base::among(cats::kCollarDyes, held.item())) {
                    const item::Patches::Found dye = item::effective(held, item::component::kDye);
                    if (dye.state == item::Patches::State::kSet && !dye.value.empty() && dye.value[0] < 16 &&
                        dye.value[0] != collar(g, row)) {
                        g.entity_sound(slot, gen::sound::kItemDyeUse, cb::Sound::kSourcePlayers, 1.0f,
                                       1.0f);  // (to that player too)
                        g.ents_.set_shown(row, ed::cat::kCollarColor, dye.value[0]);
                        g.consume(pi, hand);
                        stays_for_good();
                        used = Game::Used::kSuccess;
                        return true;
                    }
                } else if (food && g.health(row) < g.max_health(row)) {
                    g.feed_tame(row, pi, hand, 1.0f, 1.0f);
                    used = Game::Used::kSuccess;
                    return true;
                }
                used = g.mob_interact_shared(pi, row, hand);
                if (consumes(used)) return true;
                if ((row = g.ents_.by_slot(slot)) != kNone) g.tell_to_sit(row, !g.told_to_sit(row));
                used = Game::Used::kSuccess;
                return true;
            }
        } else if (food) {
            g.use_up_food(row, pi, hand);
            if ((row = g.ents_.by_slot(slot)) != kNone && g.try_to_tame(row, pi, 3) && (row = g.ents_.by_slot(slot)) != kNone)
                g.tell_to_sit(row, true);
            stays_for_good();
            if ((row = g.ents_.by_slot(slot)) != kNone) eats(g, row);
            used = Game::Used::kSuccess;
            return true;
        }
        used = g.mob_interact_shared(pi, row, hand);
        if (consumes(used)) stays_for_good();
        return true;
    }

    // ---------------------------------------------------------------------------- a cat's goals

    // CatAvoidEntityGoal: an AvoidEntityGoal of the players while it is nobody's.
    static bool avoid_can_use(T& t, const Row& row, void* state) {
        return !t.g.is_tame(t.row) && Goals::avoid_can_use(t, row, state);
    }
    static bool avoid_can_continue(T& t, const Row& row, void* state) {
        return !t.g.is_tame(t.row) && Goals::avoid_can_continue(t, row, state);
    }

    // CatTemptGoal.canUse: "super.canUse() && !cat.isTame()". (Of one that is somebody's only the count of it is left.)
    static bool tempt_can_use(T& t, const Row& row, void* state) {
        CatTemptState& s = *static_cast<CatTemptState*>(state);
        if (LIKELY(t.g.is_tame(t.row))) {
            if (s.tempt.calm_down > 0) --s.tempt.calm_down;
            return false;
        }
        return Goals::tempt_can_use(t, row, &s.tempt);
    }
    // canScare: "selectedPlayer != null && selectedPlayer.equals(player) ? false : super.canScare()"
    static bool tempt_can_continue(T& t, const Row& row, void* state) {
        CatTemptState& s = *static_cast<CatTemptState*>(state);
        const bool trusts = s.selected != 0 && s.selected == s.tempt.player;
        return (trusts || Goals::tempt_keeps_still(t, s.tempt)) && tempt_can_use(t, row, state);
    }
    // tick: one time in three hundred it takes to whoever tempts it, and one in two hundred and fifty it is wary again.
    static void tempt_tick(T& t, const Row& row, void* state) {
        CatTemptState& s = *static_cast<CatTemptState*>(state);
        Goals::tempt_tick(t, row, &s.tempt);
        if (s.selected == 0 && t.next_int(static_cast<u32>(ai::reduced_tick_delay(600))) == 0)
            s.selected = s.tempt.player;
        else if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(500))) == 0)
            s.selected = 0;
    }

    // CatRelaxOnOwnerGoal: its owner sleeps within ten blocks of it, in a bed whose foot no other cat has.
    static bool relax_can_use(T& t, const Row&, void* state) {
        CatRelaxState& s = *static_cast<CatRelaxState*>(state);
        Game& g = t.g;
        if (!g.is_tame(t.row) || g.told_to_sit(t.row)) return false;
        const u32 owner = g.owner_of(t.row);
        if (owner == kNone || owner >= g.players_.size()) return false;  // "owner instanceof Player"
        s.owner = g.ents_.handle(owner);
        if (LIKELY(!g.sleeping(owner))) return false;
        const double x = g.ents_.x[owner], y = g.ents_.y[owner], z = g.ents_.z[owner];
        if (distance_sqr(t.self, x, y, z) > 100.0) return false;
        const BlockPos at{floor_int(x), floor_int(y), floor_int(z)};
        const world::BlockState bed = g.world_.block(at.x, at.y, at.z);
        if (!lies_on(bed)) return false;
        // "getOptionalValue(BedBlock.FACING).map(bedDir -> ownerPos.relative(bedDir.getOpposite())).orElseGet(...)": every one of
        // the tag has it.
        const u32 dir = world::opposite(Game::bed_facing(bed, world::block_info_of(bed)));
        s.at = {at.x + world::kStepX[dir], at.y + world::kStepY[dir], at.z + world::kStepZ[dir]};
        return !occupied(g, t.row, s.at);
    }
    // spaceIsOccupied: another cat lies within two blocks of there, or is about to.
    static bool occupied(const Game& g, u32 row, BlockPos at) {
        const double x = static_cast<double>(at.x), y = static_cast<double>(at.y), z = static_cast<double>(at.z);
        const world::Aabb about{{x - 2.0, y - 2.0, z - 2.0}, {x + 1.0 + 2.0, y + 1.0 + 2.0, z + 1.0 + 2.0}};
        const double reach = static_cast<double>(g.push_half_width_);
        bool taken = false;
        g.push_grid_.for_each(Game::push_cell_of(about.min[0] - reach), Game::push_cell_of(about.min[2] - reach),
                              Game::push_cell_of(about.max[0] + reach), Game::push_cell_of(about.max[2] + reach), [&](u32 slot) {
                                  const u32 other = g.ents_.by_slot(slot);
                                  if (other == kNone || other == row || g.ents_.type[other] != entity_type::kCat) return;
                                  if (!world::intersects(about, g.box_of(other))) return;
                                  taken |= lies(g, other) || relaxed(g, other);
                              });
        return taken;
    }
    static bool relax_can_continue(T& t, const Row&, void* state) {
        const CatRelaxState& s = *static_cast<CatRelaxState*>(state);
        const Game& g = t.g;
        const u32 owner = g.ents_.resolve(s.owner);
        return g.is_tame(t.row) && !g.told_to_sit(t.row) && owner != kNone && g.sleeping(owner) && !occupied(g, t.row, s.at);
    }
    static void to_bed(T& t, CatRelaxState& s) {
        // (While it sits on that very bed its CatSitOnBlockGoal, which is ticked behind this one, has it sit down again in the
        // same tick: nobody is told of it.)
        if (!runs(t.mind, mobs::kGoalCatSitOnBlock)) t.g.set_sits(t.row, false);
        ai::nav_move_to_again(s.asked, t.way(), t.goer(), t.env, static_cast<double>(s.at.x), static_cast<double>(s.at.y),
                              static_cast<double>(s.at.z), 1, kToBed);
    }
    static void relax_start(T& t, const Row&, void* state) { to_bed(t, *static_cast<CatRelaxState*>(state)); }
    static void relax_tick(T& t, const Row&, void* state) {
        CatRelaxState& s = *static_cast<CatRelaxState*>(state);
        Game& g = t.g;
        const u32 owner = g.ents_.resolve(s.owner);
        if (owner == kNone) return;  // (gone since the selector last asked)
        to_bed(t, s);
        const double x = g.ents_.x[owner], y = g.ents_.y[owner], z = g.ents_.z[owner];
        if (!(distance_sqr(t.self, x, y, z) < 2.5)) return set_lying(g, t.row, false);
        if (++s.on_bed > ai::reduced_tick_delay(16)) {
            set_lying(g, t.row, true);
            set_relaxed(g, t.row, false);
        } else {
            Goals::look_at(x - t.self.x, g.eye_y(owner) - t.self.eye_y(), z - t.self.z, 45.0f, t.self.yaw, t.self.pitch);
            set_relaxed(g, t.row, true);
        }
    }
    // stop: of an owner who got up by themselves ("getSleepTimer() >= 100": deep asleep, or risen within the last ten ticks),
    // seven times in ten (EnvironmentAttributes.CAT_WAKING_UP_GIFT_CHANCE: in the morning alone), a gift.
    static void relax_stop(T& t, const Row&, void* state) {
        CatRelaxState& s = *static_cast<CatRelaxState*>(state);
        Game& g = t.g;
        set_lying(g, t.row, false);
        const u32 owner = g.ents_.resolve(s.owner);
        if (owner != kNone && g.players_[owner].sleep_counter >= 100 && g.random_float() < gift_chance(g, block_position(t.self)))
            give(t);
        s.on_bed = 0;
        if (t.row == kNone) return;
        set_relaxed(g, t.row, false);
        ai::nav_stop(t.way().nav, t.env.pool);
    }
    static float gift_chance(const Game& g, BlockPos at) {  // EnvironmentAttributes.CAT_WAKING_UP_GIFT_CHANCE
        if (UNLIKELY(g.places_ != nullptr)) return g.says_number(of_place::kGameplayCatWakingUpGiftChance, at);
        if (!g.dim_type_.has_day) return 0.0f;
        const i64 day = ((g.clocks_[reg::world_clock::kOverworld].total_ticks % 24000) + 24000) % 24000;
        return day >= cats::kGiftFrom || day < cats::kGiftUntil ? cats::kGiftChance : 0.0f;
    }
    // giveMorningGift: it is somewhere within five blocks of where it was - or of who leads it -, if there is room, and what it
    // brings lies before it.
    static void give(T& t) {
        Game& g = t.g;
        u32 about = t.row;
        if (UNLIKELY(g.leashed(t.row))) {
            const entity::Lead* lead = g.ents_.leads.find(t.slot);
            if (const u32 holder = lead->at == entity::Lead::kHeld ? g.ents_.resolve(lead->holder) : kNone; holder != kNone)
                about = holder;
        }
        const BlockPos from{floor_int(g.ents_.x[about]), floor_int(g.ents_.y[about]), floor_int(g.ents_.z[about])};
        const double x = static_cast<double>(java_sub(java_add(from.x, static_cast<i32>(t.next_int(11))), 5));
        const double y = static_cast<double>(java_sub(java_add(from.y, static_cast<i32>(t.next_int(5))), 2));
        const double z = static_cast<double>(java_sub(java_add(from.z, static_cast<i32>(t.next_int(11))), 5));
        g.random_teleport(t.slot, x, y, z, false, cats::kNoTeleport);
        // What the rest of the thought reads of where it is.
        t.self.x = g.ents_.x[t.row], t.self.y = g.ents_.y[t.row], t.self.z = g.ents_.z[t.row];
        t.self.who.bottom = t.self.y;
        // "new ItemEntity(level, (double) catPos.getX() - (double) Mth.sin(yBodyRot * 0.017453292f), catPos.getY(), ...)"
        const BlockPos at{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
        const double angle = static_cast<double>(t.mind.body_yaw * 0.017453292f);
        const double ix = static_cast<double>(at.x) - static_cast<double>(phys::mth_sin(angle));
        const double iz = static_cast<double>(at.z) + static_cast<double>(phys::mth_cos(angle));
        for (ItemStack& stack : g.mob_loot(t.row, gen::loot::kCatMorningGift))
            g.spawn_item(std::move(stack), ix, static_cast<double>(at.y), iz, 0);
        t.row = g.ents_.by_slot(t.slot);
    }

    // CatLieOnBlockGoal: "super(cat, speedModifier, searchRange, 6)", "verticalSearchStart = -2", "nextStartTick(mob) { return
    // 40; }". From -2 the search goes to 3, -3, 4, -4 ... ("y = y > 0 ? -y : 1 - y"), each a block lower ("y - 1"): it finds a
    // bed two to five blocks over it or three to seven under it, and none on its own floor. Vanilla's: there it sits (kSit).
    static bool over_open_air(T& t, BlockPos at) {
        if (!world::is_air(t.g.world_.block(at.x, at.y + 1, at.z))) return false;  // "level.isEmptyBlock(pos.above())"
        if (world::block_of(t.g.world_.block(at.x, at.y, at.z)) != world::block_of(gen::block::kChest)) return true;
        // "ChestBlockEntity.getOpenCount(level, pos) < 1"
        const world::BlockEntityRef* chest = t.g.world_.block_entity(at.x, at.y, at.z);
        return !chest || (chest->data & Game::kOpaqueBlockEntity) || t.g.chests_[chest->data].open < 1;
    }
    static constexpr BlockGoal kLie{.wanted = lies_on, .fits = over_open_air, .range = 8, .level_start = -2, .wait = 40};
    static constexpr BlockGoal kSit{.wanted = sits_on, .fits = over_open_air, .range = 8};
    static bool lie_can_use(T& t, const Row& row, void* state) {
        const Game& g = t.g;
        return g.is_tame(t.row) && !g.told_to_sit(t.row) && !lies(g, t.row) &&
               Goals::move_to_block_can_use(t, row.n, *static_cast<MoveToBlockState*>(state), kLie);
    }
    static bool lie_can_continue(T& t, const Row&, void* state) {
        return Goals::move_to_block_can_continue(t, *static_cast<MoveToBlockState*>(state), kLie);
    }
    static void block_start(T& t, const Row& row, void* state) {
        Goals::move_to_block_start(t, row.speed, *static_cast<MoveToBlockState*>(state));
        t.g.set_sits(t.row, false);
    }
    static void lie_stop(T& t, const Row&, void*) { set_lying(t.g, t.row, false); }
    static void lie_tick(T& t, const Row& row, void* state) {
        MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        Goals::move_to_block_tick(t, row.speed, s, kLie);
        t.g.set_sits(t.row, false);
        set_lying(t.g, t.row, s.reached);
    }
    // CatSitOnBlockGoal: "super(cat, speedModifier, 8)"
    static bool sit_can_use(T& t, const Row& row, void* state) {
        const Game& g = t.g;
        return g.is_tame(t.row) && !g.told_to_sit(t.row) &&
               Goals::move_to_block_can_use(t, row.n, *static_cast<MoveToBlockState*>(state), kSit);
    }
    static bool sit_can_continue(T& t, const Row&, void* state) {
        return Goals::move_to_block_can_continue(t, *static_cast<MoveToBlockState*>(state), kSit);
    }
    static void sit_stop(T& t, const Row&, void*) { t.g.set_sits(t.row, false); }
    static void sit_tick(T& t, const Row& row, void* state) {
        MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        Goals::move_to_block_tick(t, row.speed, s, kSit);
        t.g.set_sits(t.row, s.reached);
    }

    // ---------------------------------------------------------------------------- an ocelot

    static bool trusts(const Game& g, u32 row) { return g.ents_.shown(row, ed::ocelot::kTrusting) != 0; }
    static void set_trusting(Game& g, u32 row, bool on) {
        g.ents_.set_shown(row, ed::ocelot::kTrusting, on);
        keep_away(g, row, !on);
    }
    static bool ocelot_stays(const Game& g, u32 row, const ai::Mind&) {
        return trusts(g, row) || g.tick_count(row) <= static_cast<i32>(kForgetsAfter);
    }
    static void ocelot_loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        set_trusting(g, row, bool_or(tag, "Trusting", false));
    }
    static void ocelot_write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        if (const bool on = trusts(g, row); all || on) w.put_byte("Trusting", on);
    }
    // finalizeSpawn: "if (groupData == null) groupData = new AgeableMob.AgeableMobGroupData(1.0f)" - all but the first of a group
    // are young.
    static void ocelot_finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = 1.0f;
        g.finalize_shared(slot, group, reason);
    }
    // mobInteract: what is fed to one that comes for it, from less than three blocks off, has it trust one time in three -
    // everybody.
    static bool ocelot_interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const Game::Player& p = g.players_[pi];
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        const u32 slot = g.ents_.slot[row];
        const ai::Mind* m = g.mind_of(slot);
        if (!m || !runs(*m, mobs::kGoalOcelotTempt) || trusts(g, row) || held.empty() ||
            !is_food(mobs::kMobs[mobs::kMobOf[entity_type::kOcelot]], held.item()))
            return false;
        const double dx = g.ents_.x[pi] - g.ents_.x[row], dy = g.ents_.y[pi] - g.ents_.y[row],
                     dz = g.ents_.z[pi] - g.ents_.z[row];
        if (!(dx * dx + dy * dy + dz * dz < 9.0)) return false;
        constexpr u8 kTrustingFailed = 40, kTrustingSucceeded = 41;  // EntityEvent
        g.use_up_food(row, pi, hand);
        used = Game::Used::kSuccess;
        if ((row = g.ents_.by_slot(slot)) == kNone) return true;
        const bool won = g.random_int(3) == 0;
        if (won) set_trusting(g, row, true);
        g.entity_event(row, won ? kTrustingSucceeded : kTrustingFailed);
        return true;
    }
    // OcelotAvoidEntityGoal, OcelotTemptGoal: "canScare() { return super.canScare() && !ocelot.isTrusting(); }"
    static bool ocelot_avoid_can_use(T& t, const Row& row, void* state) {
        return !trusts(t.g, t.row) && Goals::avoid_can_use(t, row, state);
    }
    static bool ocelot_avoid_can_continue(T& t, const Row& row, void* state) {
        return !trusts(t.g, t.row) && Goals::avoid_can_continue(t, row, state);
    }
    static bool ocelot_tempt_can_continue(T& t, const Row& row, void* state) {
        return (trusts(t.g, t.row) || Goals::tempt_keeps_still(t, *static_cast<TemptState*>(state))) &&
               Goals::tempt_can_use(t, row, state);
    }
};
using Code = ClassCode<Feline>;

static_assert(offsetof(CatTemptState, tempt) == 0);  // (tempt_start, tempt_stop take it for a TemptGoal's)

constinit const ClassHooks kHooksCat = {
    .step = Code::step,
    .after = Code::after,
    .goes = Code::goes,
    .ambient = Code::ambient,
    .hurt_sound = Code::hurt_sound,
    .stays = Code::stays,
    .made = Code::made,
    .finalize = Code::finalize,
    .may_mate = Code::may_mate,
    .offspring = Code::offspring,
    .born = Code::born,
    .loaded = Code::loaded,
    .write = Code::write,
    .tamed = Code::tamed,
    .interact = Code::interact,
    .eats = Code::eats,
};
constinit const ClassHooks kHooksOcelot = {
    .step = Code::step,
    .goes = Code::goes,
    .stays = Code::ocelot_stays,
    .made = Code::made,
    .finalize = Code::ocelot_finalize,
    .loaded = Code::ocelot_loaded,
    .write = Code::ocelot_write,
    .interact = Code::ocelot_interact,
};

constinit const GoalOps kGoalOpsCatAvoidEntity = {
    .can_use = Code::avoid_can_use,
    .can_continue = Code::avoid_can_continue,
    .start = Goals::avoid_start,
    .stop = Goals::avoid_stop,
    .tick = Goals::avoid_tick,
    .state_size = sizeof(AvoidState),
};
constinit const GoalOps kGoalOpsOcelotAvoidEntity = {
    .can_use = Code::ocelot_avoid_can_use,
    .can_continue = Code::ocelot_avoid_can_continue,
    .start = Goals::avoid_start,
    .stop = Goals::avoid_stop,
    .tick = Goals::avoid_tick,
    .state_size = sizeof(AvoidState),
};
constinit const GoalOps kGoalOpsCatTempt = {
    .can_use = Code::tempt_can_use,
    .can_continue = Code::tempt_can_continue,
    .start = Goals::tempt_start,
    .stop = Goals::tempt_stop,
    .tick = Code::tempt_tick,
    .state_size = sizeof(CatTemptState),
};
constinit const GoalOps kGoalOpsOcelotTempt = {
    .can_use = Goals::tempt_can_use,
    .can_continue = Code::ocelot_tempt_can_continue,
    .start = Goals::tempt_start,
    .stop = Goals::tempt_stop,
    .tick = Goals::tempt_tick,
    .state_size = sizeof(TemptState),
};
constinit const GoalOps kGoalOpsCatRelaxOnOwner = {
    .can_use = Code::relax_can_use,
    .can_continue = Code::relax_can_continue,
    .start = Code::relax_start,
    .stop = Code::relax_stop,
    .tick = Code::relax_tick,
    .state_size = sizeof(CatRelaxState),
};
constinit const GoalOps kGoalOpsCatLieOnBlock = {
    .can_use = Code::lie_can_use,
    .can_continue = Code::lie_can_continue,
    .start = Code::block_start,
    .stop = Code::lie_stop,
    .tick = Code::lie_tick,
    .state_size = sizeof(MoveToBlockState),
};
constinit const GoalOps kGoalOpsCatSitOnBlock = {
    .can_use = Code::sit_can_use,
    .can_continue = Code::sit_can_continue,
    .start = Code::block_start,
    .stop = Code::sit_stop,
    .tick = Code::sit_tick,
    .state_size = sizeof(MoveToBlockState),
};
constinit const GoalOps kGoalOpsOcelotAttack = {
    .can_use = Code::attack_can_use,
    .can_continue = Code::attack_can_continue,
    .stop = Code::attack_stop,
    .tick = Code::attack_tick,
    .state_size = sizeof(OcelotAttackState),
};

}  // namespace server
