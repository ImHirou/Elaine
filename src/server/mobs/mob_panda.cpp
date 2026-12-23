// SPDX-License-Identifier: GPL-3.0-or-later
// The panda (docs/conventions/mob-ai.md, "A class's hooks"): two genes make it what it is - a lazy one lies on its back, a
// worried one runs from whoever comes near and sits out a thunderstorm with its paws over its eyes, a playful one rolls about, a
// weak one sneezes, an aggressive one bites until whom it is after is dead. All of them sit down to eat, and are bred only where
// bamboo grows.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Panda (all of it but what a client draws), and its inner classes: Gene (own/panda.hpp), PandaMoveControl, PandaPanicGoal,
//   PandaBreedGoal, PandaAttackGoal, PandaAvoidGoal, PandaSitGoal, PandaLieOnBackGoal, PandaSneezeGoal, PandaLookAtPlayerGoal,
//   PandaRollGoal, PandaHurtByTargetGoal.
// What it shows is the entity's (Store::shown); its other fields are own/panda.hpp's. Its rows: tools/mcgen/mobs/panda.py.
//
// Quirks that are kept:
//   * what a gene does to its health and its speed is done where it is born or spawns, and not where a tag says it
//   (setAttributes):
//     a weak one that /summon describes has twenty points of health;
//   * a panda that /summon makes with no tag was loaded from one that names nothing, and picks nothing up (`CanPickUpLoot`);
//   * whom its look goal was told to look at, or found while it was at something else, it remembers until it has looked.
//
// What is NOT here:
//   * the crumbs of what it eats, and the drop that flies as it sneezes: the clients' own (Level.addParticle does nothing on a
//   server);
//   * the game rule mob_drops (afterSneeze): as it is made, on;
//   * the advancement of whoever threw what it takes up (onItemPickup).
#include "server/mobs/pickup.hpp"

#include <cmath>

#include "base/among.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/tag_values.hpp"

#include "ai/control.hpp"
#include "world/block.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace eq = item::equip;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr unsigned short kPandas[] = {proto::gen::entity_type::kPanda};
constexpr double kGoesForFood = 1.2000000476837158;

ALWAYS_INLINE BlockPos block_of(const ai::Self& self) { return {floor_int(self.x), floor_int(self.y), floor_int(self.z)}; }

// PandaSitGoal.cooldown, PandaLieOnBackGoal.cooldown: the tick of its own until which it does not do it again
struct RestState {
    i32 cooldown;
};

bool eats_from_ground(const ItemStack& stack) {
    return !stack.empty() && base::among(mobs::panda::kEatsFromGround, static_cast<unsigned short>(stack.item()));
}

}  // namespace

struct Panda;
template <>
struct ClassCode<Panda> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static PandaOwn& own_of(ai::Mind& m) { return own<PandaOwn>(m, mobs::kClassPanda); }

    // ------------------------------------------------------------------------ what it shows, and what it is like

    static bool is(const Game& g, u32 row, u32 any) { return g.ents_.shown_flag(row, ed::panda::kIdFlags, any); }
    static void set(Game& g, u32 row, u32 flag, bool on) { g.ents_.set_shown_flag(row, ed::panda::kIdFlags, flag, on); }
    static i32 eat_counter(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, ed::panda::kEatCounter)); }
    static bool eating(const Game& g, u32 row) { return eat_counter(g, row) > 0; }
    static void eat(Game& g, u32 row, bool on) { g.ents_.set_shown(row, ed::panda::kEatCounter, on ? 1 : 0); }
    static i32 unhappy(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, ed::panda::kUnhappyCounter)); }

    static panda::Genes genes(const Game& g, u32 row) {
        return {static_cast<u32>(g.ents_.shown(row, ed::panda::kMainGene)),
                static_cast<u32>(g.ents_.shown(row, ed::panda::kHiddenGene))};
    }
    static void set_genes(Game& g, u32 row, const panda::Genes& of) {
        g.ents_.set_shown(row, ed::panda::kMainGene, of.main);
        g.ents_.set_shown(row, ed::panda::kHiddenGene, of.hidden);
    }
    static bool like(const Game& g, u32 row, u32 gene) {  // isLazy, isWorried ...: getVariant
        const panda::Genes of = genes(g, row);
        return panda::variant_of(of.main, of.hidden) == gene;
    }
    static bool aggressive(const Game& g, u32 row) { return like(g, row, panda::kAggressive); }
    static bool scared(const Game& g, u32 row) { return g.thundering() && like(g, row, panda::kWorried); }
    // canPerformAction
    static bool may_act(const Game& g, u32 row) {
        return !is(g, row, panda::kLies | panda::kRolls | panda::kSits) && !eating(g, row) && !scared(g, row);
    }
    static bool in_water(const Game& g, u32 row) { return g.movers_[g.ents_.slot[row]].body.in_water; }
    static bool is_baby(const Game& g, u32 row) { return g.age_of(row) < 0; }

    // ------------------------------------------------------------------------ how it is made, and its tag

    static void made(Game& g, ai::Mind& m) {  // "if (!isBaby()) setCanPickUpLoot(true)": of one just made, which is none
        g.ents_.make_cold(g.ents_.by_slot(m.slot)).bits |= entity::cold::kPickUpLoot;
    }
    // setAttributes
    static void set_attributes(Game& g, u32 row) {
        if (like(g, row, panda::kWeak))
            g.change_attribute(row, attr::kMaxHealth,
                               [](entity::Attributes& at, u32 s) { at.set_base(s, attr::kMaxHealth, 10.0); });
        if (like(g, row, panda::kLazy))
            g.change_attribute(row, attr::kMovementSpeed,
                               [](entity::Attributes& at, u32 s) { at.set_base(s, attr::kMovementSpeed, 0.07000000029802322); });
    }
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        const u32 main = panda::gene_of(g.random_int(16)), hidden = panda::gene_of(g.random_int(16));
        set_genes(g, row, {main, hidden});
        set_attributes(g, row);
        // "if (groupData == null) groupData = new AgeableMobGroupData(0.2f)"
        if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = 0.2f;
        g.finalize_shared(slot, group, reason);
    }
    // getBreedOffspring
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
        const panda::Genes of = panda::child_of(genes(g, row), genes(g, partner), [&](u32 n) { return g.random_int(n); });
        young.of_class[0] = of.main, young.of_class[1] = of.hidden;
        return true;
    }
    static void born(Game& g, u32 row, const Game::Offspring& young) {
        set_genes(g, row, {static_cast<u32>(young.of_class[0]), static_cast<u32>(young.of_class[1])});
        set_attributes(g, row);
    }

    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        const auto gene = [&](std::string_view key) -> u32 {
            const u8 named = named_entry(tag, key, panda::kGeneNames, false);
            return named ? named - 1u : panda::kNormal;
        };
        set_genes(g, row, {gene("MainGene"), gene("HiddenGene")});
        if (!bool_or(tag, "CanPickUpLoot", false)) g.ents_.make_cold(row).bits &= static_cast<u16>(~entity::cold::kPickUpLoot);
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        const panda::Genes of = genes(g, row);
        if (all || of.main != panda::kNormal) w.put_string("MainGene", panda::kGeneNames[of.main]);
        if (all || of.hidden != panda::kNormal) w.put_string("HiddenGene", panda::kGeneNames[of.hidden]);
    }

    // ------------------------------------------------------------------------ its tick

    // PandaMoveControl.tick
    static void move_control(T& t) {
        if (may_act(t.g, t.row)) ai::move_control(t.mind, t.self, t.g.world_);
    }

    // tick, behind super's. True: it goes somewhere by it.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        PandaOwn& o = own_of(m);
        bool moves = false;
        if (UNLIKELY(like(g, row, panda::kWorried))) {
            if (g.thundering() && !in_water(g, row)) {
                set(g, row, panda::kSits, true);
                eat(g, row, false);
            } else if (!eating(g, row)) {
                set(g, row, panda::kSits, false);
            }
        }
        const u32 target = g.target_of(row, m);
        if (target == kNone) o.got_bamboo = o.did_bite = false;
        if (const i32 left = unhappy(g, row); UNLIKELY(left > 0)) {
            if (target != kNone) {  // "lookAt(target, 90.0f, 90.0f)"
                const double eyes = target < g.players_.size() ? g.eye_y(target)
                                                               : g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes);
                Goals::look_at(g.ents_.x[target] - g.ents_.x[row],
                               eyes - (g.ents_.y[row] + static_cast<double>(g.size_of(row).eyes)),
                               g.ents_.z[target] - g.ents_.z[row], 90.0f, g.ents_.yaw[row], g.ents_.pitch[row]);
                moves = true;
            }
            if (left == 29 || left == 14) g.mob_play_sound(row, gen::sound::kEntityPandaCantBreed, 1.0f, 1.0f);
            g.ents_.set_shown(row, ed::panda::kUnhappyCounter, left - 1);
        }
        if (UNLIKELY(is(g, row, panda::kSneezes))) {
            const i32 since = static_cast<i32>(g.ents_.shown(row, ed::panda::kSneezeCounter)) + 1;
            g.ents_.set_shown(row, ed::panda::kSneezeCounter, since > 20 ? 0 : since);
            if (since > 20) {  // sneeze(false), afterSneeze()
                set(g, row, panda::kSneezes, false);
                sneezed(g, slot, row);
                if ((row = g.ents_.by_slot(slot)) == kNone) return false;
            } else if (since == 1) {
                g.mob_play_sound(row, gen::sound::kEntityPandaPreSneeze, 1.0f, 1.0f);
            }
        }
        if (UNLIKELY(is(g, row, panda::kRolls)))
            moves |= rolls(g, slot, row, o);
        else
            o.roll_counter = 0;
        if (is(g, row, panda::kSits)) g.ents_.pitch[row] = 0.0f;
        eats_on(g, row);
        return moves;
    }

    // handleRoll: thirty-two ticks the way it faces as it begins, up at the first of them and at three more.
    static bool rolls(Game& g, u32 slot, u32 row, PandaOwn& o) {
        if (++o.roll_counter > 32) {
            set(g, row, panda::kRolls, false);
            return false;
        }
        double &vx = g.ents_.vx[row], &vy = g.ents_.vy[row], &vz = g.ents_.vz[row];
        if (o.roll_counter == 1) {
            const double angle = static_cast<double>(g.ents_.yaw[row] * 0.017453292f);
            const float by = is_baby(g, row) ? 0.1f : 0.2f;
            o.roll[0] = vx + static_cast<double>(-phys::mth_sin(angle) * by);
            o.roll[1] = vz + static_cast<double>(phys::mth_cos(angle) * by);
            vx = o.roll[0], vy = 0.27, vz = o.roll[1];
        } else if (o.roll_counter == 7 || o.roll_counter == 15 || o.roll_counter == 23) {
            vx = 0.0, vz = 0.0;
            if (g.movers_[slot].body.on_ground) vy = 0.27;
        } else {
            vx = o.roll[0], vz = o.roll[1];
        }
        return true;
    }

    // afterSneeze: the grown ones about it that stand and do nothing jump, and one time in seven hundred there is a ball of slime
    // (BuiltInLootTables.PANDA_SNEEZE).
    static void sneezed(Game& g, u32 slot, u32 row) {
        g.mob_play_sound(row, gen::sound::kEntityPandaSneeze, 1.0f, 1.0f);
        const world::Aabb area = world::inflated(g.box_of(row), 10.0, 10.0, 10.0);
        const double reach = static_cast<double>(g.push_half_width_);
        g.push_grid_.for_each(
            g.push_cell_of(area.min[0] - reach), g.push_cell_of(area.min[2] - reach), g.push_cell_of(area.max[0] + reach),
            g.push_cell_of(area.max[2] + reach), [&](u32 near) {
                const u32 other = g.ents_.by_slot(near);
                if (other == kNone || g.ents_.type[other] != kPandas[0] || is_baby(g, other)) return;
                phys::Body& b = g.movers_[near].body;
                if (!world::intersects(area, g.box_of(other)) || !b.on_ground || b.in_water || !may_act(g, other)) return;
                phys::World w = g.phys_world(near);
                phys::Motion at = g.motion_of(other);
                phys::jump_from_ground(w, g.kind_of(near, other), at, b);
                g.store_motion(other, at, b);
                g.wake(near);
            });
        loot::Drop drops[loot::kMaxDrops];
        const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
        const u32 n = g.mob_loot(row, gen::loot::kPandaSneeze, nullptr, drops);
        for (u32 i = 0; i < n; ++i)
            if (drops[i].count > 0)
                g.spawn_item(loot::stack_of(drops[i]).with_count(static_cast<u32>(drops[i].count)), x, y, z, 10);
        g.wake(slot);
    }

    // handleEating: one that sits with something in its paws begins to eat it, and is at it for five seconds or so. What of that
    // a panda eats is gone then, and it gets up; anything else it chews on, and has it still.
    static void eats_on(Game& g, u32 row) {
        const bool holds = !g.equipment(row, eq::kMainhand).empty(), sits = is(g, row, panda::kSits);
        if (!eating(g, row) && sits && holds && !scared(g, row) && g.random_int(80) == 1)
            eat(g, row, true);
        else if (!holds || !sits)
            eat(g, row, false);
        const i32 count = eat_counter(g, row);
        if (LIKELY(count <= 0)) return;
        if (count % 5 == 0) {  // addEatingParticles
            const float volume = 0.5f + 0.5f * static_cast<float>(g.random_int(2));
            const float pitch = (g.random_float() - g.random_float()) * 0.2f + 1.0f;
            g.mob_play_sound(row, gen::sound::kEntityPandaEat, volume, pitch);
        }
        if (count > 80 && g.random_int(20) == 1) {
            if (count > 100 && eats_from_ground(g.equipment(row, eq::kMainhand))) {
                g.equip_in_world(row, eq::kMainhand, ItemStack());
                g.game_event_of(events::kEat, row);
                set(g, row, panda::kSits, false);
            }
            return eat(g, row, false);
        }
        g.ents_.set_shown(row, ed::panda::kEatCounter, count + 1);
    }

    // getAmbientSound
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        return aggressive(g, row)              ? gen::sound::kEntityPandaAggressiveAmbient
               : like(g, row, panda::kWorried) ? gen::sound::kEntityPandaWorriedAmbient
                                               : sound;
    }

    // ------------------------------------------------------------------------ a fight

    // doHurtTarget: "if (!isAggressive()) didBite = true" - and playAttackSound, where Mob's calls it: of a bite that hurt.
    static bool attack(T& t, u32 target) {
        if (!aggressive(t.g, t.row)) own_of(t.mind).did_bite = true;
        const bool hurt = t.g.hurt_target(t, target);
        if (hurt && t.row != kNone) t.g.mob_play_sound(t.row, gen::sound::kEntityPandaBite, 1.0f, 1.0f);
        return hurt;
    }
    // hurtServer: it gets up, whether that hurts it or not
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        set(g, row, panda::kSits, false);
        return g.hurt_living(row, source, damage);
    }

    // ------------------------------------------------------------------------ a hand on it, and what it takes up

    // tryToSit
    static void try_to_sit(Game& g, u32 row, ai::Mind& m, ai::Mind& way) {
        if (in_water(g, row)) return;
        m.steer.zza = 0.0f;
        ai::nav_stop(way.nav, g.path_pool_);
        set(g, row, panda::kSits, true);
    }

    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
        const u32 slot = g.ents_.slot[row];
        ai::Mind& m = *g.mind_of(slot);
        const auto in_hand = [&](u32 of) -> const ItemStack& {
            return of == 0 ? g.players_[pi].menu.inv.selected_item() : g.players_[pi].menu.inv.items[inv::kOffhand];
        };
        const ItemStack held = in_hand(hand);
        used = Game::Used::kPass;
        if (scared(g, row)) return true;
        if (is(g, row, panda::kLies)) {
            set(g, row, panda::kLies, false);
            used = Game::Used::kSuccess;
            return true;
        }
        if (held.empty() || !is_food(mobs::kMobs[mobs::kMobOf[m.type]], held.item())) {
            // "isBaby() && player.isHolding(Items.GOLDEN_DANDELION) ? super.mobInteract(player, hand) : PASS"
            const auto dandelion = [&](u32 of) { return in_hand(of).item() == gen::item::kGoldenDandelion; };
            return !(is_baby(g, row) && (dandelion(0) || dandelion(1)));
        }
        if (g.target_of(row, m) != kNone) own_of(m).got_bamboo = true;
        const i32 age = g.age_of(row);
        if (g.can_age_up(row)) {
            g.use_up_food(row, pi, hand);
            g.age_up(row, static_cast<i32>(static_cast<float>(java_sub(0, age) / 20) * 0.1f), true);
        } else if (age < 0) {
            return true;
        } else if (age == 0 && g.love_time(row) <= 0) {  // canFallInLove
            g.use_up_food(row, pi, hand);
            g.set_in_love(row, pi);
        } else if (!is(g, row, panda::kSits) && !in_water(g, row)) {
            try_to_sit(g, row, m, m);
            eat(g, row, true);
            const ItemStack had = g.equipment(row, eq::kMainhand);
            if (!had.empty() && !g.players_[pi].instabuild()) {
                g.spawn_item(had, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], 10);  // spawnAtLocation
                row = g.ents_.by_slot(slot);
            }
            g.equip_in_world(row, eq::kMainhand, ItemStack(held.item(), 1));
            g.use_up_food(g.ents_.by_slot(slot), pi, hand);
            g.wake(slot);
        } else {
            return true;
        }
        used = Game::Used::kSuccessServer;
        return true;
    }

    // canDispenserEquipIntoSlot: "slot == EquipmentSlot.MAINHAND && canPickUpLoot()"
    static bool dispensed(const Game& g, u32 row, u32 slot) {
        const entity::Cold* c = g.ents_.cold(row);
        return slot == eq::kMainhand && c && (c->bits & entity::cold::kPickUpLoot);
    }
    // pickUpItem: bamboo or cake, the whole of what lies there, with nothing in its paws.
    static bool pick_up(Game& g, u32 slot, u32 lies) {
        u32 row = g.ents_.by_slot(slot);
        const ItemStack found = g.ents_.item[g.ents_.by_slot(lies)];
        if (!g.equipment(row, eq::kMainhand).empty() || !eats_from_ground(found)) return false;
        g.equip_in_world(row, eq::kMainhand, found);
        row = g.ents_.by_slot(slot);
        g.ents_.make_cold(row).drop_chance[eq::kMainhand] = pickup::kGuaranteedDrop;  // setGuaranteedDrop
        const u32 item_row = g.ents_.by_slot(lies);                                   // "take(entity, itemStack.getCount())"
        g.scratch_.clear();
        write_packet(g.scratch_, g.s_.compression_threshold,
                     cb::TakeItemEntity{g.ents_.net_id(item_row), g.ents_.net_id(row), found.count()});
        g.tracker_.broadcast(item_row, {g.scratch_.data, g.scratch_.len}, g.out_.data());
        g.remove_item(lies);
        return true;
    }

    // ------------------------------------------------------------------------ PandaPanicGoal, PandaBreedGoal

    static bool panic_can_continue(T& t, const Row& row, void* state) {
        if (!is(t.g, t.row, panda::kSits)) return Goals::panic_can_continue(t, row, state);
        ai::nav_stop(t.way().nav, t.env.pool);
        return false;
    }

    // canFindBamboo: any of it within seven blocks, at its feet or up to two blocks over them.
    static bool bamboo_about(const T& t) {
        const BlockPos at = block_of(t.self);
        for (i32 y = 0; y < 3; ++y)
            for (i32 z = -7; z <= 7; ++z)
                for (i32 x = -7; x <= 7; ++x)
                    if (world::block_info_of(t.g.world_.block(at.x + x, at.y + y, at.z + z)).kind == gen::block_kind::kBamboo)
                        return true;
        return false;
    }
    // canUse: two in love, and nothing to eat about them: neither has a young one of it, and one of them says so - once in half a
    // minute, to the player next to it. (unhappyCooldown is behind BreedGoal's fields.)
    struct BreedsState {
        BreedState breed;
        i32 unhappy_until;
    };
    static bool breed_can_use(T& t, const Row& row, void* state) {
        BreedsState& s = *static_cast<BreedsState*>(state);
        Game& g = t.g;
        if (!Goals::breed_can_use(t, row, &s.breed) || unhappy(g, t.row) != 0) return false;
        if (bamboo_about(t)) return true;
        const i32 now = g.tick_count(t.row);
        if (s.unhappy_until > now) return false;
        g.ents_.set_shown(t.row, ed::panda::kUnhappyCounter, 32);
        s.unhappy_until = java_add(now, 600);
        // "lookAtPlayerGoal.setTarget(level.getNearestPlayer(BREED_TARGETING, panda))": forNonCombat().range(8.0) - or nobody.
        Game::Targeting how;
        how.range = 8.0;
        const u32 player = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [](u32) { return true; });
        PandaOwn& o = own_of(t.mind);
        o.told_to_look = true, o.told_at = player == kNone ? 0 : g.ents_.handle(player);
        return false;
    }

    // ------------------------------------------------------------------------ PandaAttackGoal, PandaAvoidGoal

    static bool attack_can_use(T& t, const Row& row, void* state) {
        return may_act(t.g, t.row) && Goals::melee_can_use(t, row, state);
    }
    static bool avoid_can_use(T& t, const Row& row, void* state) {
        return like(t.g, t.row, panda::kWorried) && may_act(t.g, t.row) && Goals::avoid_can_use(t, row, state);
    }

    // ------------------------------------------------------------------------ PandaSitGoal, PandaLieOnBackGoal, PandaSneezeGoal

    static u32 food_about(T& t, double reach) {
        const world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        return t.g.first_item_in(t.slot, world::inflated(box, reach, reach, reach), eats_from_ground);
    }
    static bool holds_something(const T& t) { return !t.g.equipment(t.row, eq::kMainhand).empty(); }

    static bool sit_can_use(T& t, const Row&, void* state) {
        Game& g = t.g;
        if (static_cast<RestState*>(state)->cooldown > g.tick_count(t.row) || is_baby(g, t.row) || t.self.in_water ||
            !may_act(g, t.row) || unhappy(g, t.row) > 0)
            return false;
        return holds_something(t) || food_about(t, 6.0) != kNone;
    }
    // Both it and lying: it goes on until it is in water, or a draw ends it - of a lazy one, only the rarer of the two.
    static bool rest_can_continue(T& t, const Row&, void*) {
        if (t.self.in_water) return false;
        if (!like(t.g, t.row, panda::kLazy) && t.next_int(static_cast<u32>(ai::reduced_tick_delay(600))) == 1) return false;
        return t.next_int(static_cast<u32>(ai::reduced_tick_delay(2000))) != 1;
    }
    static void sit_start(T& t, const Row&, void* state) {
        if (holds_something(t)) {
            try_to_sit(t.g, t.row, t.mind, t.way());
        } else if (const u32 item = food_about(t, 8.0); item != kNone) {
            const Game& g = t.g;
            ai::nav_move_to_entity(t.way(), t.goer(), t.env,
                                   {floor_int(g.ents_.x[item]), floor_int(g.ents_.y[item]), floor_int(g.ents_.z[item])},
                                   kGoesForFood);
        }
        static_cast<RestState*>(state)->cooldown = 0;
    }
    static void sit_tick(T& t, const Row&, void*) {
        if (!is(t.g, t.row, panda::kSits) && holds_something(t)) try_to_sit(t.g, t.row, t.mind, t.way());
    }
    // stop: what it still holds it drops, and sits down to nothing for ten seconds to a minute (three minutes, if it is not
    // lazy).
    static void sit_stop(T& t, const Row&, void* state) {
        Game& g = t.g;
        if (const ItemStack held = g.equipment(t.row, eq::kMainhand); !held.empty()) {
            g.spawn_item(held, t.self.x, t.self.y, t.self.z, 10);  // spawnAtLocation
            t.row = g.ents_.by_slot(t.slot);
            g.equip_in_world(t.row, eq::kMainhand, ItemStack());
            const i32 seconds = static_cast<i32>(t.next_int(like(g, t.row, panda::kLazy) ? 50 : 150)) + 10;
            static_cast<RestState*>(state)->cooldown = java_add(g.tick_count(t.row), seconds * 20);
        }
        set(g, t.row, panda::kSits, false);
    }

    static bool lie_can_use(T& t, const Row&, void* state) {
        return static_cast<RestState*>(state)->cooldown < t.g.tick_count(t.row) && like(t.g, t.row, panda::kLazy) &&
               may_act(t.g, t.row) && t.next_int(static_cast<u32>(ai::reduced_tick_delay(400))) == 1;
    }
    static void lie_start(T& t, const Row&, void* state) {
        set(t.g, t.row, panda::kLies, true);
        static_cast<RestState*>(state)->cooldown = 0;
    }
    static void lie_stop(T& t, const Row&, void* state) {
        set(t.g, t.row, panda::kLies, false);
        static_cast<RestState*>(state)->cooldown = java_add(t.g.tick_count(t.row), 200);
    }

    static bool sneeze_can_use(T& t, const Row&, void*) {
        if (LIKELY(!is_baby(t.g, t.row)) || !may_act(t.g, t.row)) return false;
        if (like(t.g, t.row, panda::kWeak) && t.next_int(static_cast<u32>(ai::reduced_tick_delay(500))) == 1) return true;
        return t.next_int(static_cast<u32>(ai::reduced_tick_delay(6000))) == 1;
    }
    static void sneeze_start(T& t, const Row&, void*) { set(t.g, t.row, panda::kSneezes, true); }
    static bool once(T&, const Row&, void*) { return false; }  // canContinueToUse: "return false"

    // ------------------------------------------------------------------------ PandaLookAtPlayerGoal, PandaRollGoal

    // setTarget: whom the breeding goal had it look at is its `lookAt` from then on.
    static LookAtState& told(T& t, void* state) {
        LookAtState& s = *static_cast<LookAtState*>(state);
        if (PandaOwn& o = own_of(t.mind); UNLIKELY(o.told_to_look)) s.look_at = o.told_at, o.told_to_look = false;
        return s;
    }
    static bool look_can_use(T& t, const Row& row, void* state) {
        LookAtState& s = told(t, state);
        if (t.next_float() >= row.f[1]) return false;
        if (s.look_at == 0)
            if (const u32 found = Goals::whom_to_look_at(t, row); found != kNone) s.look_at = t.g.ents_.handle(found);
        return s.look_at != 0 && may_act(t.g, t.row);
    }
    static bool look_can_continue(T& t, const Row& row, void* state) {
        return told(t, state).look_at != 0 && Goals::look_at_player_can_continue(t, row, state);
    }
    static void look_stop(T& t, const Row&, void* state) { told(t, state).look_at = 0; }
    static void look_tick(T& t, const Row& row, void* state) {
        if (told(t, state).look_at != 0) Goals::look_at_player_tick(t, row, state);
    }

    // Of a young one or a playful one, on the ground: towards a drop ahead of it always, and else now and then.
    static bool roll_can_use(T& t, const Row&, void*) {
        const bool playful = like(t.g, t.row, panda::kPlayful);
        if (LIKELY(!playful && !is_baby(t.g, t.row)) || !t.self.on_ground || !may_act(t.g, t.row)) return false;
        const double angle = static_cast<double>(t.self.yaw * 0.017453292f);
        const auto step = [](float along) { return static_cast<double>(std::fabs(along)) > 0.5 ? (along > 0.0f ? 1 : -1) : 0; };
        const i32 dx = step(-phys::mth_sin(angle)), dz = step(phys::mth_cos(angle));
        const BlockPos at = block_of(t.self);
        if (world::is_air(t.g.world_.block(at.x + dx, at.y - 1, at.z + dz))) return true;
        if (playful && t.next_int(static_cast<u32>(ai::reduced_tick_delay(60))) == 1) return true;
        return t.next_int(static_cast<u32>(ai::reduced_tick_delay(500))) == 1;
    }
    static void roll_start(T& t, const Row&, void*) { set(t.g, t.row, panda::kRolls, true); }

    // ------------------------------------------------------------------------ PandaHurtByTargetGoal

    // canContinueToUse: once it has bitten, or was given bamboo, it lets be whoever hurt it.
    static bool hurt_by_can_continue(T& t, const Row& row, void* state) {
        const PandaOwn& o = own_of(t.mind);
        if (!o.got_bamboo && !o.did_bite) return Goals::target_can_continue(t, row, state);
        t.g.set_target(t.row, t.mind, kNone);
        return false;
    }
    // ...and alertOther: "other instanceof Panda && ((Panda) other).isAggressive()".
    static void hurt_by_start(T& t, const Row& row, void* state) {
        Goals::hurt_by_start(t, row, state);
        if (const u32 by = t.g.last_hurt_by_mob(t.row); by != kNone) t.g.alert_others(t, kPandas, by, false, aggressive);
    }
};

using PandaCode = ClassCode<Panda>;

constinit const ClassHooks kHooksPanda = {
    .move_control = PandaCode::move_control,
    .after = PandaCode::after,
    .ambient = PandaCode::ambient,
    .attack = PandaCode::attack,
    .hurt = PandaCode::hurt,
    .made = PandaCode::made,
    .finalize = PandaCode::finalize,
    .offspring = PandaCode::offspring,
    .born = PandaCode::born,
    .loaded = PandaCode::loaded,
    .write = PandaCode::write,
    .interact = PandaCode::interact,
    .dispensed = PandaCode::dispensed,
    .pick_up = PandaCode::pick_up,
};

constinit const GoalOps kGoalOpsPandaPanic = {.can_use = Goals::panic_can_use,
                                              .can_continue = PandaCode::panic_can_continue,
                                              .start = Goals::panic_start,
                                              .stop = Goals::panic_stop,
                                              .state_size = sizeof(PanicState)};
constinit const GoalOps kGoalOpsPandaBreed = {.can_use = PandaCode::breed_can_use,
                                              .can_continue = Goals::breed_can_continue,
                                              .stop = Goals::breed_stop,
                                              .tick = Goals::breed_tick,
                                              .state_size = sizeof(PandaCode::BreedsState)};
constinit const GoalOps kGoalOpsPandaAttack = {.can_use = PandaCode::attack_can_use,
                                               .can_continue = Goals::melee_can_continue,
                                               .start = Goals::melee_start,
                                               .stop = Goals::melee_stop,
                                               .tick = Goals::melee_tick,
                                               .state_size = sizeof(MeleeState)};
constinit const GoalOps kGoalOpsPandaAvoid = {.can_use = PandaCode::avoid_can_use,
                                              .can_continue = Goals::avoid_can_continue,
                                              .start = Goals::avoid_start,
                                              .stop = Goals::avoid_stop,
                                              .tick = Goals::avoid_tick,
                                              .state_size = sizeof(AvoidState)};
constinit const GoalOps kGoalOpsPandaSit = {.can_use = PandaCode::sit_can_use,
                                            .can_continue = PandaCode::rest_can_continue,
                                            .start = PandaCode::sit_start,
                                            .stop = PandaCode::sit_stop,
                                            .tick = PandaCode::sit_tick,
                                            .state_size = sizeof(RestState)};
constinit const GoalOps kGoalOpsPandaLieOnBack = {.can_use = PandaCode::lie_can_use,
                                                  .can_continue = PandaCode::rest_can_continue,
                                                  .start = PandaCode::lie_start,
                                                  .stop = PandaCode::lie_stop,
                                                  .state_size = sizeof(RestState)};
constinit const GoalOps kGoalOpsPandaSneeze = {
    .can_use = PandaCode::sneeze_can_use, .can_continue = PandaCode::once, .start = PandaCode::sneeze_start};
constinit const GoalOps kGoalOpsPandaLookAtPlayer = {.can_use = PandaCode::look_can_use,
                                                     .can_continue = PandaCode::look_can_continue,
                                                     .start = Goals::look_at_player_start,
                                                     .stop = PandaCode::look_stop,
                                                     .tick = PandaCode::look_tick,
                                                     .state_size = sizeof(LookAtState)};
constinit const GoalOps kGoalOpsPandaRoll = {
    .can_use = PandaCode::roll_can_use, .can_continue = PandaCode::once, .start = PandaCode::roll_start};
constinit const GoalOps kGoalOpsPandaHurtByTarget = {.can_use = Goals::hurt_by_can_use,
                                                     .can_continue = PandaCode::hurt_by_can_continue,
                                                     .start = PandaCode::hurt_by_start,
                                                     .stop = Goals::target_stop,
                                                     .state_size = sizeof(TargetState)};

}  // namespace server
