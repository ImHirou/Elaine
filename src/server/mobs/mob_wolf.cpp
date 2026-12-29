// SPDX-License-Identifier: GPL-3.0-or-later
// A wolf (net.minecraft.world.entity.animal.wolf.Wolf, 26.3): wild it lets a player be until one hurts it, hunts, keeps away from
// llamas and begs for a bone; one that is somebody's (docs/conventions/taming.md) sits, follows and fights for them, wears an
// armor and a collar. Each function is named for the method it follows:
//   Wolf - all of it but what a table has: tools/mcgen/mobs/wolf.py says of each method where it is
//   Wolf$WolfAvoidEntityGoal, BegGoal                      its own goals; the others are its kind's, or what is tame's
//   Llama$LlamaAttackWolfGoal's selector                   "!((Wolf) target).isTame()"
// and elsewhere: whose the last hit is of one that a tame wolf bit (LivingEntity.resolvePlayerResponsibleForDamage:
// Game::hurt_by_player), its armor under its owner's shears (put_on_others.cpp), whether it can be led (entities/leashes.cpp),
// what the stack of its egg says (Game::take_stack_components), where it spawns (gen_spawning).
//
// What is NOT here: what a client draws of what it is shown: the angle its head and its tail are held at, how wet it looks, the
// drops it shakes off.
//
// Its anger is NeutralMob's (mob_enderman.cpp). A dispenser puts armor on a wolf that may pick things up and on no other: neither
// Wolf nor TamableAnimal says anything else of it than Mob ("canDispenserEquipIntoSlot: return canPickUpLoot()").
#include <algorithm>
#include <cmath>

#include "ai/control.hpp"
#include "base/among.hpp"
#include "entity/variant_choice.hpp"
#include "item/codec.hpp"
#include "item/combat.hpp"
#include "item/components.hpp"
#include "item/equippable.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/pickup.hpp"
#include "server/mobs/spawning.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace events = proto::gen::game_event;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr double kWildHealth = 8.0, kTameHealth = 40.0;  // START_HEALTH, TAME_HEALTH
constexpr float kArmorRepairUnit = 0.125f;               // ARMOR_REPAIR_UNIT
constexpr i32 kDefaultCollar = 14;                       // DEFAULT_COLLAR_COLOR: DyeColor.RED
constexpr u8 kEventShakes = 8, kEventStopsShaking = 56;  // (what a client begins and ends the shaking of itself by)

struct BegState {
    u64 player;     // player: an entity handle
    i32 look_time;  // lookTime
};

}  // namespace

struct Wolf;
template <>
struct ClassCode<Wolf> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;
    using Used = Game::Used;

    static WolfOwn& own_of(ai::Mind& m) { return own<WolfOwn>(m, mobs::kClassWolf); }
    static NeutralOwn* neutral(ai::Mind& m) { return &own_of(m).anger; }
    static i32 collar(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, ed::wolf::kCollarColor)); }

    // canArmorAbsorb: whether what it wears takes a hit in its place.
    static bool absorbs(const Game& g, u32 row, const entity::DamageSource& source) {
        const ItemStack& armor = g.equipment(row, eq::kBody);
        return !armor.empty() && armor.item() == gen::item::kWolfArmor && !source.is(dmg::kTagBypassesWolfArmor);
    }

    // DATA_ANGER_END_TIME: whoever sees it is shown until when it is angry.
    static void anger_ends(Game& g, u32 row, i64 end) { g.ents_.set_shown(row, ed::wolf::kAngerEndTime, end); }

    // ---- its tick

    // getMaxHeadXRot: "isInSittingPose() ? 20 : super.getMaxHeadXRot()"
    static void self(const Game& g, u32 row, const ai::Mind&, ai::Self& s) {
        if (g.sits(row)) s.max_head_x = 20;
    }

    // The tails of aiStep and of tick: one that is wet, stands and is going nowhere shakes itself - two seconds, unless it gets
    // wet again. (Of one that rests, too: all that it asks is in its own state, but for the rain.)
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        WolfOwn& o = own_of(m);
        if (UNLIKELY(o.wet) && !o.shaking && m.nav.done() && g.movers_[slot].body.on_ground) {
            o.shaking = true, o.shake = 0.0f;
            g.entity_event(row, kEventShakes);
        }
        g.update_persistent_anger(row, m, true);
        // tick, behind super's: "if (!isAlive()) return"
        if (UNLIKELY(!g.alive(row))) return false;
        if (UNLIKELY(g.in_water_or_rain(row))) {
            o.wet = true;
            if (o.shaking) {
                g.entity_event(row, kEventStopsShaking);
                o.shaking = false, o.shake = 0.0f;  // cancelShake
            }
        } else if (UNLIKELY(o.shaking)) {
            if (o.shake == 0.0f) {
                const float pitch = (g.random_float() - g.random_float()) * 0.2f + 1.0f;
                g.mob_play_sound(row, snd::kEntityWolfShake, dmg::kEntity[entity_type::kWolf].volume, pitch);
                g.game_event_of(events::kEntityAction, row);
            }
            const float before = o.shake;  // shakeAnimO
            o.shake = o.shake + 0.05f;
            if (before >= 2.0f) o.wet = o.shaking = false, o.shake = 0.0f;
        }
        return false;  // (nothing of its body: it may rest and shake itself)
    }

    // getAmbientSound: it growls while it is angry; else one time in three it pants - or whines, of one that is somebody's and
    // has less than half its health.
    static u32 ambient(Game& g, u32 row, const ai::Mind& m, u32 sound) {
        const entity::Cold* c = g.ents_.cold(row);
        const u32 variant = c && c->sound ? c->sound - 1u : static_cast<u32>(reg::wolf_sound_variant::kClassic);
        const mobs::wolf::Voice& voice = mobs::wolf::kVoices[variant * 2 + (c && c->age < 0 ? 1 : 0)];
        if (g.angry(own<WolfOwn>(m, mobs::kClassWolf).anger)) return voice.growl;
        if (g.random_int(3) != 0) return sound;
        return g.is_tame(row) && g.health(row) < 20.0f ? voice.whine : voice.pant;
    }

    // ---- a fight

    static u32 hurt_sound(const Game& g, u32 row, const entity::DamageSource& source, bool death, u32 sound) {
        return !death && absorbs(g, row, source) ? static_cast<u32>(snd::kItemWolfArmorDamage) : sound;
    }

    // hurtServer: whatever hurts it, it does not stay sitting for that.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        if (g.invulnerable_to(row, source)) return false;
        g.tell_to_sit(row, false);
        return g.hurt_living(row, source, damage);
    }

    // actuallyHurt: its armor wears by the whole of the hit, and it is not hurt at all; it is heard to crack, and chips fly.
    static void actually_hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        if (LIKELY(!absorbs(g, row, source))) return g.actually_hurt(row, source, damage);
        const ItemStack& armor = g.equipment(row, eq::kBody);
        const u32 before = wolf_armor_cracks(item::damage_value(armor), item::max_damage(armor));
        g.wear(row, eq::kBody, java_int(std::ceil(static_cast<double>(damage))));
        const ItemStack& left = g.equipment(row, eq::kBody);  // ("byDamage(getBodyArmorItem())": NONE of nothing)
        const bool wears = !left.empty() && left.damageable();
        if (before == (wears ? wolf_armor_cracks(item::damage_value(left), item::max_damage(left)) : 0u)) return;
        g.mob_play_sound(row, snd::kItemWolfArmorCrack, 1.0f, 1.0f);
        g.send_particles(gen::particle::kItem, g.ents_.x[row], g.ents_.y[row] + 1.0, g.ents_.z[row], 20, 0.2, 0.1, 0.2, 0.1,
                         gen::item::kArmadilloScute);
    }

    static void die(Game& g, u32 row, const entity::DamageSource&) {
        if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) {
            WolfOwn& o = own_of(*m);
            o.wet = o.shaking = false, o.shake = 0.0f;
        }
    }

    // wantsToAttack, of whom its owner is after, or who is after its owner.
    static bool wants_to_attack(const Game& g, u32, u32 target, u32 owner) {
        const u32 type = g.ents_.type[target], np = static_cast<u32>(g.players_.size());
        if (type == entity_type::kCreeper || type == entity_type::kGhast || type == entity_type::kArmorStand) return false;
        if (type == entity_type::kWolf) return !g.is_tame(target) || !g.owned_by(target, owner);
        // "target instanceof Player && owner instanceof Player && !owner.canHarmPlayer(target)"
        if (target < np && owner < np && !g.can_harm_player(owner, target)) return false;
        // "horse.isTamed()" - a camel is, whatever its flag says
        if (entity::is_horse(type)) return !entity::is_camel(type) && !g.ents_.horse_flag(target, entity::horse::kTame);
        return !(entity::is_tamable(type) && g.is_tame(target));
    }

    // ---- how it is made, and its young

    // DATA_ANGER_END_TIME is made -1, where the field of another neutral mob begins at nought.
    static void made(Game&, ai::Mind& m) { own_of(m).anger.anger_end = -1; }

    // applyTamingSideEffects
    static void tamed(Game& g, u32 row, bool side_effects) {
        if (!side_effects) return;
        const bool tame = g.is_tame(row);
        g.change_attribute(row, attr::kMaxHealth, [tame](entity::Attributes& at, u32 s) {
            at.set_base(s, attr::kMaxHealth, tame ? kTameHealth : kWildHealth);
        });
        if (tame) g.set_health(row, static_cast<float>(kTameHealth));
    }

    // WolfSoundVariants.pickRandomSoundVariant: Registry.getRandom.
    static u32 random_sound(Game& g) { return g.random_entry(reg::wolf_sound_variant::kRegistry); }

    // finalizeSpawn: the first of a pack is what lives in its biome, and the others are what it is (WolfPackData: none of them is
    // young); each has a voice of its own.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        if (group.coat < 0) {
            const BlockPos at{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
            if (const entity::VariantChoice* const of = entity::variant_choice[entity::kWolfVariants]; UNLIKELY(of != nullptr)) {
                // (Where none comes there is no pack either: "if (selectedVariant.isPresent()) { setVariant(..); groupData = new
                // WolfPackData(..); }".)
                const u32 variant = g.choose_variant(*of, at);
                if (variant != entity::VariantChoice::kNothing) group.coat = static_cast<i16>(variant);
            } else {
                const u16 biome = g.biome_at(at.x, at.y, at.z);
                g.random_int(1);  // Util.getRandomSafe(selected, random)
                group.coat = biome < std::size(mobs::wolf::kVariantOf) ? static_cast<i16>(mobs::wolf::kVariantOf[biome])
                                                                       : static_cast<i16>(reg::wolf_variant::kPale);
            }
            if (group.coat >= 0) group.kind = SpawnGroup::kAgeable, group.baby_chance = 0.0f;
        }
        if (group.coat >= 0) g.set_variant(row, static_cast<u32>(group.coat));
        g.set_sound_variant(row, random_sound(g));
        g.finalize_shared(slot, group, reason);
    }

    // canMate: both are somebody's, and the other does not sit. (That they are two, of one type and in love, is asked already.)
    static bool may_mate(const Game& g, u32 row, u32 partner) { return g.is_tame(row) && g.is_tame(partner) && !g.sits(partner); }

    // getBreedOffspring: one of the two; of two that are somebody's, with a collar of what their two make together. Its owner is
    // tame_offspring's. (`of_class`: the collar, the voice.)
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
        const entity::Cold* of = g.ents_.cold(g.random_int(2) != 0 ? row : partner);
        young.variant = of ? of->variant : 0;
        young.of_class[0] =
            g.is_tame(row) ? g.mixed_dye(static_cast<u8>(collar(g, row)), static_cast<u8>(collar(g, partner))) : kDefaultCollar;
        young.of_class[1] = random_sound(g);
        return true;
    }
    static void born(Game& g, u32 row, const Game::Offspring& young) {
        g.ents_.set_shown(row, ed::wolf::kCollarColor, young.of_class[0]);
        g.set_sound_variant(row, static_cast<u32>(young.of_class[1]));
    }

    // ---- its tag. (What it is one of, and its voice: "variant", "sound_variant", as any animal's - save/entity_tags.cpp.)
    static void loaded(Game& g, u32 row, ai::Mind&, const nbt::Tag& tag) {
        g.ents_.set_shown(row, ed::wolf::kCollarColor, dye_or(tag, "CollarColor", kDefaultCollar));
    }
    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        if (const i32 colour = collar(g, row); all || colour != kDefaultCollar)
            w.put_byte("CollarColor", static_cast<i8>(colour));
    }

    // ---- a hand on it

    // What sitting down and standing up begin with: "jumping = false; navigation.stop(); setTarget(null)".
    static void stops(Game& g, u32 row, ai::Mind& m) {
        m.steer.jumping = false;
        ai::nav_stop(m.nav, g.path_pool_);
        g.set_target(row, m, kNone);
    }

    // mobInteract
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Used& used) {
        const Inventory& inv = g.players_[pi].menu.inv;
        const ItemStack held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];  // (a copy: the hand changes)
        const u32 item = held.empty() ? 0 : held.item(), slot = g.ents_.slot[row];
        ai::Mind& m = *g.mind_of(slot);
        if (!g.is_tame(row)) {
            // A bone, one time in three: tryToTame.
            if (held.empty() || item != gen::item::kBone || g.angry(own_of(m).anger)) return false;
            g.consume(pi, hand);
            if (g.try_to_tame(row, pi, 3) && (row = g.ents_.by_slot(slot)) != kNone) {
                ai::nav_stop(m.nav, g.path_pool_);
                g.set_target(row, m, kNone);
                g.tell_to_sit(row, true);
            }
            used = Used::kSuccessServer;
            return true;
        }
        const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[entity_type::kWolf]];
        if (!held.empty() && is_food(mob, item) && g.health(row) < g.max_health(row)) {
            g.feed_tame(row, pi, hand, 2.0f, 2.0f);
            used = Used::kSuccess;
            return true;
        }
        if (!held.empty() && g.owned_by(row, pi)) {
            // A dye - and one of the colour its collar has already is as an empty hand: it sits down for it, or gets up.
            const bool dyes = base::among(mobs::wolf::kCollarDyes, item);
            if (const item::Patches::Found dye = item::effective(held, item::component::kDye);
                dyes && dye.state == item::Patches::State::kSet && !dye.value.empty() && dye.value[0] != collar(g, row)) {
                // "level().playSound(player, this, SoundEvents.DYE_USE, SoundSource.PLAYERS)": that player's client makes its
                // own.
                g.entity_sound(g.ents_.slot[row], gen::sound::kItemDyeUse, cb::Sound::kSourcePlayers, 1.0f, 1.0f, pi);
                g.ents_.set_shown(row, ed::wolf::kCollarColor, dye.value[0]);
                g.consume(pi, hand);
                used = Used::kSuccess;
                return true;
            }
            const bool armored = g.wears_rightly(row, eq::kBody);  // isWearingBodyArmor
            // isEquippableInSlot(itemStack, BODY)
            if (!dyes && held.equip_slot() == eq::kBody && g.can_use_slot(row, eq::kBody) &&
                item::fits(held, entity_type::kWolf) && !armored && g.age_of(row) >= 0) {
                g.equip_in_world(row, eq::kBody, held.with_count(1));  // setItemSlotAndDropWhenKilled
                g.ents_.make_cold(row).drop_chance[eq::kBody] = pickup::kGuaranteedDrop;
                g.consume(pi, hand);
                used = Used::kSuccess;
                return true;
            }
            if (const ItemStack& armor = g.equipment(row, eq::kBody); !dyes && g.sits(row) && armored && armor.damageable() &&
                                                                      item::damage_value(armor) > 0 && loot::mends(armor, held)) {
                // ("itemStack.shrink(1)": and Player.interactOn gives a creative player its count back)
                g.consume(pi, hand);
                g.mob_play_sound(row, snd::kItemWolfArmorRepair, 1.0f, 1.0f);
                const i32 unit = java_int(static_cast<double>(static_cast<float>(item::max_damage(armor)) * kArmorRepairUnit));
                g.set_damage(row, eq::kBody, std::max(0, java_sub(item::damage_value(armor), unit)));
                used = Used::kSuccess;
                return true;
            }
        }
        // "super.mobInteract(player, hand)" - and what does nothing to it has it sit down, or stand up.
        used = g.mob_interact_shared(pi, row, hand);
        if (used != Used::kPass && used != Used::kFail) return true;
        if ((row = g.ents_.by_slot(slot)) == kNone || !g.owned_by(row, pi)) return true;
        g.tell_to_sit(row, !g.told_to_sit(row));
        stops(g, row, m);
        g.without_item_ = true;  // "SUCCESS.withoutItem()"
        used = Used::kSuccess;
        return true;
    }

    // ---- Wolf$WolfAvoidEntityGoal: an AvoidEntityGoal of a llama that is strong enough, by a draw of five - and no goal of one
    // that is somebody's. It is after nobody while it runs.
    static bool avoid_llama_can_use(T& t, const Row& row, void* state) {
        // ("if (super.canUse() && toAvoid instanceof Llama llama) return !wolf.isTame() && avoidLlama(llama)": what costs no
        // search for a way is asked first here.)
        if (t.g.is_tame(t.row) || !Goals::avoid_can_use(t, row, state)) return false;
        const u32 llama = t.g.ents_.resolve(static_cast<const AvoidState*>(state)->to_avoid);
        const entity::Cold* c = llama == kNone ? nullptr : t.g.ents_.cold(llama);
        const i32 strength = c ? static_cast<i32>(c->llama_strength) : 0;
        return strength >= static_cast<i32>(t.next_int(5)) || Goals::avoid_not_used(t, state);
    }
    static void avoid_llama_start(T& t, const Row& row, void* state) {
        t.g.set_target(t.row, t.mind, kNone);
        Goals::avoid_start(t, row, state);
    }
    static void avoid_llama_tick(T& t, const Row& row, void* state) {
        t.g.set_target(t.row, t.mind, kNone);
        Goals::avoid_tick(t, row, state);
    }

    // ---- BegGoal: it looks at the nearest player, its head to one side, for as long as that one holds a bone or something it
    // eats.
    static bool holds_interesting(const Game& g, u32 pi) {
        const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[entity_type::kWolf]];
        const auto is = [&](const ItemStack& held) {
            return !held.empty() && (held.item() == gen::item::kBone || is_food(mob, held.item()));
        };
        const Inventory& inv = g.players_[pi].menu.inv;
        return is(inv.selected_item()) || is(inv.items[inv::kOffhand]);
    }
    static bool beg_can_use(T& t, const Row& row, void* state) {
        Game::Targeting how;  // forNonCombat().range(lookDistance)
        how.range = static_cast<double>(row.f[0]);
        const u32 player = t.g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [](u32) { return true; });
        static_cast<BegState*>(state)->player = player == kNone ? 0 : t.g.ents_.handle(player);
        return player != kNone && holds_interesting(t.g, player);
    }
    static bool beg_can_continue(T& t, const Row& row, void* state) {
        const BegState& s = *static_cast<const BegState*>(state);
        const Game& g = t.g;
        const u32 pi = g.ents_.resolve(s.player);
        if (pi >= g.players_.size() || !g.alive(pi)) return false;
        const double dx = t.self.x - g.ents_.x[pi], dy = t.self.y - g.ents_.y[pi], dz = t.self.z - g.ents_.z[pi];
        if (!(dx * dx + dy * dy + dz * dz <= static_cast<double>(row.f[0] * row.f[0]))) return false;
        return s.look_time > 0 && holds_interesting(g, pi);
    }
    static void beg_start(T& t, const Row&, void* state) {
        t.g.ents_.set_shown(t.row, ed::wolf::kInterested, 1);  // setIsInterested
        static_cast<BegState*>(state)->look_time = ai::adjusted_tick_delay(40 + static_cast<i32>(t.next_int(40)), false);
    }
    static void beg_stop(T& t, const Row&, void* state) {
        t.g.ents_.set_shown(t.row, ed::wolf::kInterested, 0);
        static_cast<BegState*>(state)->player = 0;
    }
    static void beg_tick(T& t, const Row&, void* state) {
        BegState& s = *static_cast<BegState*>(state);
        const Game& g = t.g;
        if (const u32 pi = g.ents_.resolve(s.player); pi < g.players_.size())
            ai::set_look_at(t.mind, g.ents_.x[pi], g.eye_y(pi), g.ents_.z[pi], 10.0f, static_cast<float>(t.self.max_head_x));
        --s.look_time;
    }

    static bool wild(const T& t, u32 who) { return !t.g.is_tame(who); }
};

bool kSelectFnWildWolf(const Game::MobTick& t, u32 who) { return ClassCode<Wolf>::wild(t, who); }

constinit const ClassHooks kHooksWolf = {
    .self = ClassCode<Wolf>::self,
    .after = ClassCode<Wolf>::after,
    .ambient = ClassCode<Wolf>::ambient,
    .hurt_sound = ClassCode<Wolf>::hurt_sound,
    .neutral = ClassCode<Wolf>::neutral,
    .anger_ends = ClassCode<Wolf>::anger_ends,
    .hurt = ClassCode<Wolf>::hurt,
    .actually_hurt = ClassCode<Wolf>::actually_hurt,
    .die = ClassCode<Wolf>::die,
    .made = ClassCode<Wolf>::made,
    .finalize = ClassCode<Wolf>::finalize,
    .may_mate = ClassCode<Wolf>::may_mate,
    .offspring = ClassCode<Wolf>::offspring,
    .born = ClassCode<Wolf>::born,
    .loaded = ClassCode<Wolf>::loaded,
    .write = ClassCode<Wolf>::write,
    .tamed = ClassCode<Wolf>::tamed,
    .wants_to_attack = ClassCode<Wolf>::wants_to_attack,
    .interact = ClassCode<Wolf>::interact,
};

constinit const GoalOps kGoalOpsWolfAvoidEntity = {.can_use = ClassCode<Wolf>::avoid_llama_can_use,
                                                   .can_continue = Goals::avoid_can_continue,
                                                   .start = ClassCode<Wolf>::avoid_llama_start,
                                                   .stop = Goals::avoid_stop,
                                                   .tick = ClassCode<Wolf>::avoid_llama_tick,
                                                   .state_size = sizeof(AvoidState)};
constinit const GoalOps kGoalOpsBeg = {.can_use = ClassCode<Wolf>::beg_can_use,
                                       .can_continue = ClassCode<Wolf>::beg_can_continue,
                                       .start = ClassCode<Wolf>::beg_start,
                                       .stop = ClassCode<Wolf>::beg_stop,
                                       .tick = ClassCode<Wolf>::beg_tick,
                                       .state_size = sizeof(BegState)};

}  // namespace server
