// SPDX-License-Identifier: GPL-3.0-or-later
// The fox (docs/conventions/mob-ai.md, "A class's hooks"): it sleeps by day under a roof, and strolls through villages by night;
// it creeps up to a chicken or a rabbit and jumps on it - and may end up with its head in the snow; it runs from whoever it does
// not trust, and carries in its mouth what it finds, eats it after half a minute, and drops it for something to eat; it picks
// berries; and one that was born to a player's hands trusts that player, and goes for whoever hurts them.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Fox (all of it but what a client draws), and its inner classes: FoxFloatGoal, FaceplantGoal, FoxPanicGoal, FoxBreedGoal,
//   StalkPreyGoal, FoxPounceGoal, SeekShelterGoal, FoxMeleeAttackGoal, FoxBehaviorGoal, SleepGoal, PerchAndSearchGoal,
//   FoxFollowParentGoal, FoxStrollThroughVillageGoal (and StrollThroughVillageGoal, whose only class that is), FoxEatBerriesGoal,
//   FoxSearchForItemsGoal, FoxLookAtPlayerGoal, DefendTrustedTargetGoal, FoxMoveControl, FoxLookControl,
//   FoxAlertableEntitiesSelector, FoxGroupData, Variant.
// What it shows is the entity's (Store::shown); its other fields are own/fox.hpp's. Its rows: tools/mcgen/mobs/fox.py.
//
// Quirks that are kept:
//   * whom it hunts first is settled the first time setTargetGoals runs - a goal that is there already is not added again -: a
//   fox
//     that /summon makes is loaded from a tag with nothing in it before finalizeSpawn makes it white, and hunts as a red one
//     does; one that was bred, or that an egg made of another fox, hunts nothing until it has been loaded once;
//   * that same tag says that it picks nothing up (`CanPickUpLoot`, false where it is missing);
//   * whoever hurt whom it trusts is gone for only if that one has hurt somebody ("getLastHurtMob() != null"; the second half of
//     that question - within six hundred of its own ticks from now - is always so);
//   * a bush it stands by is picked in every tick of the goal, and whether there is one to pick is asked in every other one
//     (canContinueToUse): one time in two it is picked twice, bare as it is by then;
//   * a pounce asks whether its target goes the way it faces, which of whatever lives is one and the same ("getMotionDirection()
//     == getDirection()": Entity's answers by its yaw).
//
// What is NOT here:
//   * statistics and advancements (ANIMALS_BRED, BRED_ANIMALS, THROWN_ITEM_PICKED_UP_BY_ENTITY);
//   * whom it trusts and who is in another dimension: that one it cannot see hurt (EntityReference.getEntity asks every level) -
//   and,
//     as there, it looks at no second one for it.
#include "server/mobs/pickup.hpp"

#include <algorithm>
#include <cmath>

#include "base/among.hpp"
#include "item/food.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/tag_values.hpp"

#include "ai/control.hpp"
#include "world/block.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace ed = proto::gen::entity_data;
namespace eq = item::equip;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u8 kEventCrumbs = 45;  // EntityEvent.FOX_EAT
constexpr double kPicksUpSpeed = 1.2000000476837158;

ALWAYS_INLINE double distance_sqr(const ai::Self& self, double x, double y, double z) {
    const double dx = self.x - x, dy = self.y - y, dz = self.z - z;
    return dx * dx + dy * dy + dz * dz;
}
ALWAYS_INLINE BlockPos block_of(const ai::Self& self) { return {floor_int(self.x), floor_int(self.y), floor_int(self.z)}; }

// StrollThroughVillageGoal.wantedPos
struct VillageState {
    BlockPos wanted;
    bool some;
};
struct EatBerriesState {
    MoveToBlockState move;
    i32 waited;  // ticksWaited
};
struct FaceplantState {
    i32 countdown;
};
struct PerchState {
    double rel_x, rel_z;
    i32 look_time, looks_left;  // lookTime, looksRemaining
};

}  // namespace

struct Fox;
template <>
struct ClassCode<Fox> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static FoxOwn& own_of(ai::Mind& m) { return own<FoxOwn>(m, mobs::kClassFox); }

    // ------------------------------------------------------------------------ what it shows

    static bool is(const Game& g, u32 row, u32 any) { return g.ents_.shown_flag(row, ed::fox::kFlags, any); }
    static void set(Game& g, u32 row, u32 flags, bool on) {
        g.ents_.set_shown_flag(row, ed::fox::kFlags, flags, on);
        // (...and to its steps: Entity.isCrouching, which Fox answers by its flag.)
        if (const u32 slot = g.ents_.slot[row]; (flags & fox::kCrouches) && slot < g.movers_.size())
            g.movers_[slot].body.crouches = on;
    }
    static void clear_states(Game& g, u32 row) { set(g, row, fox::kStates, false); }
    static bool can_move(const Game& g, u32 row) { return !is(g, row, fox::kSleeps | fox::kSits | fox::kFaceplanted); }

    static bool trusts(const Game& g, u32 row, u32 who) {
        Uuid of;
        for (const u32 data : {ed::fox::kTrustedId0, ed::fox::kTrustedId1})
            if (g.ents_.shown_uuid(row, data, of) && of == g.ents_.uuid[who]) return true;
        return false;
    }
    // addTrustedEntity: the first it trusts stays that, and whoever comes behind is the second.
    static void add_trusted(Game& g, u32 row, const Uuid& who) {
        Uuid first;
        const bool has = g.ents_.shown_uuid(row, ed::fox::kTrustedId0, first);
        g.ents_.set_shown_uuid(row, has ? ed::fox::kTrustedId1 : ed::fox::kTrustedId0, &who);
    }

    // ------------------------------------------------------------------------ how it is made, and its tag

    // Fox's constructor - and SleepGoal's, SeekShelterGoal's, which registerGoals makes.
    static void made(Game& g, ai::Mind& m) {
        const u32 row = g.ents_.by_slot(m.slot);
        g.ents_.make_cold(row).bits |= entity::cold::kPickUpLoot;  // setCanPickUpLoot(true)
        ai::nav_set_required_length(m.nav, 32.0f, static_cast<float>(g.ents_.attrs.value(m.slot, entity::attr::kFollowRange)));
        FoxOwn& o = own_of(m);
        o.sleep_in = static_cast<i32>(g.random_int(static_cast<u32>(fox::kNapWait)));
        o.shelter_in = ai::reduced_tick_delay(100);
    }

    // setTargetGoals
    static void set_target_goals(Game& g, u32 row, ai::Mind& m) {
        FoxOwn& o = own_of(m);
        if (o.hunts == fox::kNothing) o.hunts = g.ents_.shown(row, ed::fox::kType) == fox::kRed ? fox::kAsRed : fox::kAsSnow;
    }

    static bool equip(Game& g, u32 slot, float) {
        struct Draws {
            Game& g;
            float next_float() { return g.random_float(); }
            bool next_bool() { return g.random_int(2) != 0; }
        };
        if (const u32 held = fox::mouthful(Draws{g})) g.set_mob_item(g.ents_.by_slot(slot), eq::kMainhand, ItemStack(held, 1));
        return g.ents_.by_slot(slot) != kNone;
    }

    // finalizeSpawn: its colour by the biome, or that of the first of its group; and from the third on they are young.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        const u16 biome = g.biome_at(floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row]));
        i32 variant = base::among(mobs::fox::kSnowBiomes, biome) ? fox::kSnow : fox::kRed;
        bool baby = false;
        if (group.kind == SpawnGroup::kAgeable && group.coat >= 0) {  // "groupData instanceof FoxGroupData"
            variant = group.coat;
            baby = group.size >= 2;
        } else {
            group.kind = SpawnGroup::kAgeable, group.size = 0, group.baby_chance = 0.0f;  // "super(false)"
            group.coat = static_cast<i16>(variant);
        }
        g.ents_.set_shown(row, ed::fox::kType, variant);
        if (baby) g.set_age(row, -24000);
        if (ai::Mind* m = g.mind_of(slot)) set_target_goals(g, row, *m);
        if (!equip(g, slot, 0.0f)) return;
        g.finalize_shared(slot, group, reason);
    }

    // getBreedOffspring - "baby.setVariant(random.nextBoolean() ? getVariant() : partner.getVariant())" -, and of two that are
    // bred (an egg asks a fox and itself) FoxBreedGoal.breed: it trusts whoever fed the one, and whoever fed the other.
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
        young.of_class[0] = g.ents_.shown(g.random_int(2) != 0 ? row : partner, ed::fox::kType);
        if (row == partner) return true;
        // Animal.getLoveCause: a ServerPlayer, in whichever dimension - nobody, of one who has left.
        const auto cause = [&](u32 of, Uuid& who) {
            return g.love_cause(of, who) && (g.ents_.find(who) < g.players_.size() || g.others_.who(who) != nullptr);
        };
        Uuid fed[2];
        const bool one = cause(row, fed[0]), other = cause(partner, fed[1]);
        const auto trusts = [&](const Uuid& who) {
            i64* const at = young.of_class + 2 + 2 * young.of_class[1]++;
            at[0] = static_cast<i64>(who.hi), at[1] = static_cast<i64>(who.lo);
        };
        if (one) trusts(fed[0]);
        if (other && !(one && fed[0] == fed[1])) trusts(fed[1]);
        return true;
    }
    static void born(Game& g, u32 row, const Game::Offspring& young) {
        g.ents_.set_shown(row, ed::fox::kType, young.of_class[0]);
        for (i64 i = 0; i < young.of_class[1]; ++i)
            add_trusted(g, row, {static_cast<u64>(young.of_class[2 + 2 * i]), static_cast<u64>(young.of_class[3 + 2 * i])});
    }
    // onOffspringSpawnedFromEgg
    static void egg_used(Game& g, u32, u32 pi, u32 young) { add_trusted(g, young, g.ents_.uuid[pi]); }

    // readAdditionalSaveData
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        // "input.read("Trusted", TRUSTED_LIST_CODEC)": of a list what of it is a UUID (ListCodec goes on without the rest) - of
        // more than two, the first and the last.
        g.ents_.set_shown_uuid(row, ed::fox::kTrustedId0, nullptr);
        g.ents_.set_shown_uuid(row, ed::fox::kTrustedId1, nullptr);
        if (const nbt::Tag list = tag.get("Trusted"); list.collection())
            for (const nbt::Tag e : list.elements())
                if (Uuid who; uuid_of(e, who)) add_trusted(g, row, who);
        set(g, row, fox::kSleeps, bool_or(tag, "Sleeping", false));
        g.ents_.set_shown(row, ed::fox::kType, str_or(tag, "Type", "red") == "snow" ? fox::kSnow : fox::kRed);
        set(g, row, fox::kSits, bool_or(tag, "Sitting", false));
        set(g, row, fox::kCrouches, bool_or(tag, "Crouching", false));
        // (Mob's own: what the constructor said of it is over with the first tag that is read.)
        if (!bool_or(tag, "CanPickUpLoot", false)) g.ents_.make_cold(row).bits &= static_cast<u16>(~entity::cold::kPickUpLoot);
        set_target_goals(g, row, m);
    }

    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        std::vector<Uuid> trusted;
        Uuid who;
        for (const u32 data : {ed::fox::kTrustedId0, ed::fox::kTrustedId1})
            if (g.ents_.shown_uuid(row, data, who)) trusted.push_back(who);
        const bool snow = g.ents_.shown(row, ed::fox::kType) == fox::kSnow;
        if (all || !trusted.empty()) put_uuids(w, "Trusted", trusted);
        if (all || is(g, row, fox::kSleeps)) w.put_byte("Sleeping", is(g, row, fox::kSleeps));
        if (all || snow) w.put_string("Type", snow ? "snow" : "red");
        if (all || is(g, row, fox::kSits)) w.put_byte("Sitting", is(g, row, fox::kSits));
        if (all || is(g, row, fox::kCrouches)) w.put_byte("Crouching", is(g, row, fox::kCrouches));
    }

    // ------------------------------------------------------------------------ its tick

    // isConsumableFood: "itemStack.has(DataComponents.FOOD) && itemStack.has(DataComponents.CONSUMABLE)"
    static bool consumable_food(const ItemStack& stack) {
        const item::Edible e = item::edible_of(stack);
        return e.food && e.consumed();
    }

    // aiStep, ahead of super's: what is in its mouth, and that it stalks nobody who is not there.
    static bool before(Game& g, u32 slot, u32& row, ai::Mind& m) {
        FoxOwn& o = own_of(m);
        if (LIKELY(!g.dead_or_dying(row) && !g.no_ai(row))) {
            o.since_eaten = java_add(o.since_eaten, 1);
            const bool target = g.target_of(row, m) != kNone;
            // canEat: "isConsumableFood(itemInMouth) && getTarget() == null && onGround() && !isSleeping()" (asked where it
            // counts)
            if (UNLIKELY(o.since_eaten > fox::kChewsAfter) && !target && g.movers_[slot].body.on_ground &&
                !is(g, row, fox::kSleeps) && consumable_food(g.equipment(row, eq::kMainhand))) {
                if (o.since_eaten > fox::kEatsAfter) {
                    g.mob_consumes(slot, eq::kMainhand);
                    o.since_eaten = 0;
                    if ((row = g.ents_.by_slot(slot)) == kNone) return false;
                } else if (g.random_float() < 0.1f) {
                    eats(g, row);
                    g.entity_event(row, kEventCrumbs);
                }
            }
            if (!target && is(g, row, fox::kCrouches | fox::kInterested)) set(g, row, fox::kCrouches | fox::kInterested, false);
        }
        if (UNLIKELY(is(g, row, fox::kSleeps)) || UNLIKELY(g.dead_or_dying(row)))
            m.steer.jumping = false, m.steer.xxa = 0.0f, m.steer.zza = 0.0f;
        return true;
    }
    // playEatingSound
    static void eats(Game& g, u32 row) { g.mob_play_sound(row, gen::sound::kEntityFoxEat, 1.0f, 1.0f); }

    // aiStep, behind super's: one that defends somebody is heard. LivingEntity.tick: "if (isSleeping()) setXRot(0.0f)". And tick,
    // behind super's: what wakes it, what has it stand up, the snow about its head, and how low it is by now.
    static bool after(Game& g, u32 slot, u32 row, ai::Mind& m) {
        if (UNLIKELY(is(g, row, fox::kDefends)) && g.random_float() < 0.05f)
            g.mob_play_sound(row, gen::sound::kEntityFoxAggro, 1.0f, 1.0f);
        if (UNLIKELY(is(g, row, fox::kSleeps))) g.ents_.pitch[row] = 0.0f;
        if (LIKELY(!g.no_ai(row))) {
            const bool in_water = g.movers_[slot].body.in_water;
            if (is(g, row, fox::kSleeps) && (in_water || g.target_of(row, m) != kNone || g.thundering()))
                set(g, row, fox::kSleeps, false);
            if (is(g, row, fox::kSits) && (in_water || is(g, row, fox::kSleeps))) set(g, row, fox::kSits, false);
            if (UNLIKELY(is(g, row, fox::kFaceplanted)) && g.random_float() < 0.2f) {
                const BlockPos pos{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
                g.level_event(2001, pos, static_cast<i32>(g.world_.block(pos.x, pos.y, pos.z)));
            }
        }
        FoxOwn& o = own_of(m);
        o.crouch = UNLIKELY(is(g, row, fox::kCrouches)) ? std::min(o.crouch + 0.2f, fox::kLowest) : 0.0f;
        return false;
    }

    // FoxMoveControl.tick, FoxLookControl.tick and resetXRotOnTick
    static void move_control(T& t) {
        if (can_move(t.g, t.row)) ai::move_control(t.mind, t.self, t.g.world_);
    }
    static void look_control(T& t) {
        if (UNLIKELY(is(t.g, t.row, fox::kSleeps))) return;
        const bool keeps_pitch = is(t.g, t.row, fox::kPounces | fox::kCrouches | fox::kInterested | fox::kFaceplanted);
        ai::look_control(t.mind, t.self, keeps_pitch, &t.way().nav);
    }

    // isSleeping
    static bool sleeps(const Game& g, u32 row) { return is(g, row, fox::kSleeps); }

    // getAmbientSound says FOX_SCREECH: by night, one time in ten, with nobody within sixteen blocks
    // ("getEntitiesOfClass(Player.class, getBoundingBox().inflate(16.0, 16.0, 16.0), EntitySelector.NO_SPECTATORS)").
    static bool screeches(Game& g, u32 row) {
        if (g.bright_outside() || !(g.random_float() < 0.1f)) return false;
        const world::Aabb about = world::inflated(g.box_of(row), 16.0, 16.0, 16.0);
        for (const u32 pi : g.players_near(chunk_of(g.ents_.x[row]), chunk_of(g.ents_.z[row])).players)
            if (!g.players_[pi].spectator() && !(g.ents_.flags[pi] & entity::flag::kGone) &&
                world::intersects(about, g.box_of(pi)))
                return false;
        return true;
    }
    // playAmbientSound: "if (ambient == FOX_SCREECH) playSound(ambient, 2.0f, getVoicePitch())", else super's - which asks
    // getAmbientSound anew, and may be told of a screech as loud as any sound.
    static u32 ambient(Game& g, u32 row, const ai::Mind&, u32 sound) {
        if (is(g, row, fox::kSleeps)) return gen::sound::kEntityFoxSleep;
        if (!screeches(g, row)) return screeches(g, row) ? static_cast<u32>(gen::sound::kEntityFoxScreech) : sound;
        const float pitch = (g.random_float() - g.random_float()) * 0.2f + (g.age_of(row) < 0 ? 1.5f : 1.0f);
        g.mob_play_sound(row, gen::sound::kEntityFoxScreech, 2.0f, pitch);
        return mobs::kNoSound;
    }

    // setTarget: "if (isDefending() && target == null) setDefending(false)"
    static void set_target(Game& g, u32 row, ai::Mind&, u32& target) {
        if (target == kNone && UNLIKELY(is(g, row, fox::kDefends))) set(g, row, fox::kDefends, false);
    }

    // ------------------------------------------------------------------------ what is in its mouth

    // canDispenserEquipIntoSlot: "slot == EquipmentSlot.MAINHAND && canPickUpLoot()"
    static Answer dispenser_slot(const Game&, u32, u32 slot) { return slot == eq::kMainhand ? Answer::kSuper : Answer::kNo; }
    // canHoldItem
    static Answer can_hold(const Game& g, u32 row, const ItemStack& stack) {
        const ItemStack& held = g.equipment(row, eq::kMainhand);
        if (held.empty()) return Answer::kYes;
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        return answer(m && own<FoxOwn>(*m, mobs::kClassFox).since_eaten > 0 && consumable_food(stack) && !consumable_food(held));
    }
    // pickUpItem: one of what lies there, the rest beside it; what it had before is spat out, a block ahead of it.
    static bool pick_up(Game& g, u32 slot, u32 lies) {
        u32 row = g.ents_.by_slot(slot);
        const ItemStack found = g.ents_.item[g.ents_.by_slot(lies)];
        if (can_hold(g, row, found) != Answer::kYes) return false;
        if (found.count() > 1) {  // dropItemStack: "new ItemEntity(level(), getX(), getY(), getZ(), itemStack)" - no delay
            g.spawn_item(found.with_count(found.count() - 1), g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], 0);
            row = g.ents_.by_slot(slot);
        }
        if (const ItemStack held = g.equipment(row, eq::kMainhand); !held.empty()) {  // spitOutItem
            ai::Self looks{};
            looks.pitch = g.ents_.pitch[row], looks.head_yaw = g.ents_.yaw[row];  // getLookAngle: by its yRot
            double ahead[3];
            Goals::looks_along(looks, ahead);
            const u32 spat = g.spawn_item(held, g.ents_.x[row] + ahead[0], g.ents_.y[row] + 1.0, g.ents_.z[row] + ahead[2], 40);
            row = g.ents_.by_slot(slot);
            if (spat != kNone) g.set_item_thrower(spat, g.ents_.uuid[row]);
            g.mob_play_sound(row, gen::sound::kEntityFoxSpit, 1.0f, 1.0f);
        }
        g.equip_in_world(row, eq::kMainhand, found.with_count(1));
        row = g.ents_.by_slot(slot);
        g.ents_.make_cold(row).drop_chance[eq::kMainhand] = pickup::kGuaranteedDrop;
        // "take(entity, itemStack.getCount())", behind "itemStack.split(1)": of a stack in which nothing is left.
        const u32 item_row = g.ents_.by_slot(lies);
        g.scratch_.clear();
        write_packet(g.scratch_, g.s_.compression_threshold,
                     cb::TakeItemEntity{g.ents_.net_id(item_row), g.ents_.net_id(row), 0});
        g.tracker_.broadcast(item_row, {g.scratch_.data, g.scratch_.len}, g.out_.data());
        g.remove_item(lies);
        own_of(*g.mind_of(slot)).since_eaten = 0;
        return true;
    }
    // dropAllDeathLoot: what is in its mouth falls first, whoever killed it and however old it is.
    static void drops_first(Game& g, u32 row, const entity::DamageSource&) {
        const ItemStack held = g.equipment(row, eq::kMainhand);
        if (held.empty()) return;
        const u32 slot = g.ents_.slot[row];
        g.spawn_item(held, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], 10);  // spawnAtLocation
        g.equip_in_world(g.ents_.by_slot(slot), eq::kMainhand, ItemStack());
    }

    // ------------------------------------------------------------------------ whom its goals ask about

    // registerGoals' lambda 2: "AVOID_PLAYERS.test(entity) && !trusts(entity) && !isDefending()", of a player - who does not
    // sneak, and plays ("!entity.isDiscrete() && NO_CREATIVE_OR_SPECTATOR.test(entity)").
    static bool shuns(const T& t, u32 who) {
        const Game& g = t.g;
        if (g.ents_.shared_flags[who] >> entity::shared_flag::kShiftKeyDown & 1) return false;
        if (who < g.players_.size() && (g.players_[who].spectator() || g.players_[who].instabuild())) return false;
        return !trusts(g, t.row, who) && !is(g, t.row, fox::kDefends);
    }
    // ...3: "!((Wolf) entity).isTame() && !isDefending()", and 4: "!isDefending()".
    static bool shuns_wild(const T& t, u32 who) { return !t.g.is_tame(who) && at_peace(t); }
    static bool at_peace(const T& t) { return !is(t.g, t.row, fox::kDefends); }

    static bool stalkable(u32 type) { return type == entity_type::kChicken || type == entity_type::kRabbit; }
    static bool path_clear(const T& t, u32 target) {
        return fox::path_clear(t.g.ents_.x[target] - t.self.x, t.g.ents_.z[target] - t.self.z, [&](double x, i32 up, double z) {
            return world::is_replaceable(t.g.world_.block(floor_int(t.self.x + x), floor_int(t.self.y + static_cast<double>(up)),
                                                          floor_int(t.self.z + z)));
        });
    }
    static double eye_of(const Game& g, u32 who) {
        return who < g.players_.size() ? g.eye_y(who) : g.ents_.y[who] + static_cast<double>(g.size_of(who).eyes);
    }
    static void look(T& t, u32 target, float yaw_speed, float pitch_max) {
        ai::set_look_at(t.mind, t.g.ents_.x[target], eye_of(t.g, target), t.g.ents_.z[target], yaw_speed, pitch_max);
    }
    static double distance_to(const T& t, u32 who) {
        return distance_sqr(t.self, t.g.ents_.x[who], t.g.ents_.y[who], t.g.ents_.z[who]);
    }

    // FoxBehaviorGoal.hasShelter
    static bool has_shelter(T& t) {
        const double top = t.self.y + static_cast<double>(t.self.height);
        const BlockPos pos{floor_int(t.self.x), floor_int(top), floor_int(t.self.z)};
        return !t.g.sees_sky(pos) && !(Goals::walk_value(&t, pos) < 0.0f);
    }
    // FoxBehaviorGoal.alertable: anybody within twelve blocks who startles it, behind a wall too - by
    // FoxAlertableEntitiesSelector no fox, every chicken, rabbit and monster, what may be tame only while it is not, no player
    // who has everything or watches, nobody it trusts; and of all others who does not sleep or sneak.
    static bool alertable(T& t) {
        Game& g = t.g;
        world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        area = world::inflated(area, 12.0, 6.0, 12.0);
        Game::Targeting how;
        how.combat = true, how.range = 12.0, how.line_of_sight = false;
        bool any = false;  // (the first is enough)
        const auto startles = [&](u32 who) {
            const u32 type = g.ents_.type[who];
            if (type == entity_type::kFox) return false;
            if (base::among(mobs::fox::kStartles, static_cast<unsigned short>(type))) return true;
            if (entity::is_tamable(type)) return !g.is_tame(who);
            if (who < g.players_.size() && (g.players_[who].spectator() || g.players_[who].instabuild())) return false;
            return !trusts(g, t.row, who) && !g.sleeping(who) &&
                   !(g.ents_.shared_flags[who] >> entity::shared_flag::kShiftKeyDown & 1);
        };
        g.nearest_where(
            t, [](u32 type) { return entity_type::kInfo[type].living; }, area, how, t.self.x, t.self.y, t.self.z,
            [&](u32 who) {
                any = any || (who != t.row && startles(who) && g.can_target(t, who, how));
                return false;
            });
        return any;
    }

    // ------------------------------------------------------------------------ FoxFloatGoal, FaceplantGoal, FoxPanicGoal,
    // FoxBreedGoal

    // "isInFluidDeeperThan(0.25, fluid) || isInLava()"
    static bool float_can_use(T& t, const Row&, void*) { return t.g.movers_[t.slot].body.water_height > 0.25 || t.self.in_lava; }
    static void clears_start(T& t, const Row&, void*) { clear_states(t.g, t.row); }

    static bool faceplant_can_use(T& t, const Row&, void*) { return is(t.g, t.row, fox::kFaceplanted); }
    static bool faceplant_can_continue(T& t, const Row&, void* state) {
        return is(t.g, t.row, fox::kFaceplanted) && static_cast<FaceplantState*>(state)->countdown > 0;
    }
    static void faceplant_start(T&, const Row&, void* state) {
        static_cast<FaceplantState*>(state)->countdown = ai::adjusted_tick_delay(40, false);
    }
    static void faceplant_stop(T& t, const Row&, void*) { set(t.g, t.row, fox::kFaceplanted, false); }
    static void faceplant_tick(T&, const Row&, void* state) { --static_cast<FaceplantState*>(state)->countdown; }

    static bool panic_can_use(T& t, const Row& row, void* state) {
        return !is(t.g, t.row, fox::kDefends) && Goals::panic_can_use(t, row, state);
    }

    static void breed_start(T& t, const Row&, void* state) {
        clear_states(t.g, t.row);
        if (const u32 partner = t.g.ents_.resolve(static_cast<BreedState*>(state)->partner); partner != kNone)
            clear_states(t.g, partner);
    }

    // ------------------------------------------------------------------------ StalkPreyGoal, FoxPounceGoal

    // (whoever `target_of` gives is alive: Mob.getTarget)
    static bool stalk_can_use(T& t, const Row&, void*) {
        const u32 target = t.g.target_of(t.row, t.mind);
        return target != kNone && stalkable(t.g.ents_.type[target]) && distance_to(t, target) > 36.0 && !t.mind.steer.jumping &&
               !is(t.g, t.row, fox::kSleeps | fox::kCrouches | fox::kInterested);
    }
    static void stalk_start(T& t, const Row&, void*) { set(t.g, t.row, fox::kSits | fox::kFaceplanted, false); }
    static void stalk_stop(T& t, const Row&, void*) {
        const u32 target = t.g.target_of(t.row, t.mind);
        if (target == kNone || !path_clear(t, target)) return set(t.g, t.row, fox::kInterested | fox::kCrouches, false);
        creep(t);
        look(t, target, static_cast<float>(t.self.max_head_y), static_cast<float>(t.self.max_head_x));
    }
    static void stalk_tick(T& t, const Row&, void*) {
        const u32 target = t.g.target_of(t.row, t.mind);
        if (target == kNone) return;
        look(t, target, static_cast<float>(t.self.max_head_y), static_cast<float>(t.self.max_head_x));
        if (distance_to(t, target) <= 36.0)
            creep(t);
        else
            ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_at(t.g, target), 1.5);
    }
    static void creep(T& t) {
        set(t.g, t.row, fox::kInterested | fox::kCrouches, true);
        ai::nav_stop(t.way().nav, t.env.pool);
    }
    static BlockPos block_at(const Game& g, u32 row) {
        return {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
    }

    static bool pounce_can_use(T& t, const Row&, void*) {
        if (LIKELY(own_of(t.mind).crouch != fox::kLowest)) return false;  // isFullyCrouched
        const u32 target = t.g.target_of(t.row, t.mind);
        if (target == kNone) return false;
        if (path_clear(t, target)) return true;
        // "getNavigation().createPath(target, 0)": looked for, and not walked.
        ai::Nav& nav = t.way().nav;
        if (ai::Path* path = ai::nav_create_path(t.way(), t.goer(), t.env, block_at(t.g, target), 0); path != nav.path)
            t.env.pool.drop(path);
        set(t.g, t.row, fox::kCrouches | fox::kInterested, false);
        return false;
    }
    static bool pounce_can_continue(T& t, const Row&, void*) {
        if (t.g.target_of(t.row, t.mind) == kNone) return false;
        const double up = t.g.ents_.vy[t.row];
        return (up * up >= 0.05000000074505806 || std::fabs(t.self.pitch) >= 15.0f || !t.self.on_ground) &&
               !is(t.g, t.row, fox::kFaceplanted);
    }
    static void pounce_start(T& t, const Row&, void*) {
        Game& g = t.g;
        t.mind.steer.jumping = true;  // setJumping(true): until its JumpControl ticks, at the end of this thought
        set(g, t.row, fox::kPounces, true);
        set(g, t.row, fox::kInterested, false);
        if (const u32 target = g.target_of(t.row, t.mind); target != kNone) {
            look(t, target, 60.0f, 30.0f);
            double to[3] = {g.ents_.x[target] - t.self.x, g.ents_.y[target] - t.self.y, g.ents_.z[target] - t.self.z};
            const double length = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
            for (double& v : to) v = length < 9.999999747378752E-6 ? 0.0 : v / length;  // Vec3.normalize
            g.ents_.vx[t.row] = g.ents_.vx[t.row] + to[0] * 0.8;
            g.ents_.vy[t.row] = g.ents_.vy[t.row] + 0.9;
            g.ents_.vz[t.row] = g.ents_.vz[t.row] + to[2] * 0.8;
        }
        ai::nav_stop(t.way().nav, t.env.pool);
    }
    static void pounce_stop(T& t, const Row&, void*) {
        set(t.g, t.row, fox::kCrouches | fox::kInterested | fox::kPounces, false);
        own_of(t.mind).crouch = 0.0f;
    }
    static void pounce_tick(T& t, const Row&, void*) {
        Game& g = t.g;
        const u32 target = g.target_of(t.row, t.mind);
        if (target != kNone) look(t, target, 60.0f, 30.0f);
        const double vel[3] = {g.ents_.vx[t.row], g.ents_.vy[t.row], g.ents_.vz[t.row]};
        if (!is(g, t.row, fox::kFaceplanted)) {
            float& pitch = t.self.pitch;
            if (vel[1] * vel[1] < 0.029999999329447746 && pitch != 0.0f)
                pitch = phys::clamp_pitch(pitch + 0.2f * ai::wrap_degrees(0.0f - pitch));  // Mth.rotLerp(0.2f, getXRot(), 0.0f)
            else if (float now; fox::pounce_pitch(vel, t.mind.steer.jumping, now))
                pitch = phys::clamp_pitch(now);
        }
        if (target != kNone) {  // "distanceTo(target) <= 2.0f": in floats
            const float x = static_cast<float>(t.self.x - g.ents_.x[target]),
                        y = static_cast<float>(t.self.y - g.ents_.y[target]);
            const float z = static_cast<float>(t.self.z - g.ents_.z[target]);
            if (std::sqrt(x * x + y * y + z * z) <= 2.0f) {
                g.mob_attack(t, target);
                return;
            }
        }
        // It comes down head first where a layer of snow lies: there it sticks.
        const BlockPos at = block_of(t.self);
        if (!(t.self.pitch > 0.0f) || !t.self.on_ground || static_cast<float>(vel[1]) == 0.0f ||
            world::block_of(g.world_.block(at.x, at.y, at.z)) != world::block_of(gen::block::kSnow))
            return;
        t.self.pitch = 60.0f;
        g.set_target(t.row, t.mind, kNone);
        set(g, t.row, fox::kFaceplanted, true);
    }

    // ------------------------------------------------------------------------ SeekShelterGoal, FoxMeleeAttackGoal

    // Out of a thunderstorm at once; out of the sun, away from a village, once in a hundred looks (fifty, the first time).
    static bool shelter_can_use(T& t, const Row&, void* state) {
        Game& g = t.g;
        if (is(g, t.row, fox::kSleeps) || g.target_of(t.row, t.mind) != kNone) return false;
        FleeSunState& s = *static_cast<FleeSunState*>(state);
        const BlockPos pos = block_of(t.self);
        if (UNLIKELY(g.thundering()) && g.sees_sky(pos)) return Goals::set_wanted_pos(t, s);
        i32& interval = own_of(t.mind).shelter_in;
        if (interval > 0) {
            --interval;
            return false;
        }
        interval = 100;
        return g.bright_outside() && g.sees_sky(pos) && !g.is_village(pos) && Goals::set_wanted_pos(t, s);
    }
    static void shelter_start(T& t, const Row& row, void* state) {
        clear_states(t.g, t.row);
        Goals::flee_sun_start(t, row, state);
    }

    static bool melee_can_use(T& t, const Row& row, void* state) {
        return !is(t.g, t.row, fox::kSits | fox::kSleeps | fox::kCrouches | fox::kFaceplanted) &&
               Goals::melee_can_use(t, row, state);
    }
    static void melee_start(T& t, const Row& row, void* state) {
        set(t.g, t.row, fox::kInterested, false);
        Goals::melee_start(t, row, state);
    }
    // ...with a checkAndPerformAttack of its own: a bite, that is heard whether it hurt or not, and no swing of an arm.
    static void melee_tick(T& t, const Row& row, void* state) {
        u32 target;
        if (!Goals::melee_chase(t, row, state, target)) return;
        i32& until_attack = static_cast<MeleeState*>(state)->until_attack;
        if (until_attack > 0 || !t.g.within_melee_range(t, target) || !t.g.sees(t, target)) return;  // canPerformAttack
        until_attack = 20;  // resetAttackCooldown: adjustedTickDelay(20) of a goal that asks for every tick
        t.g.mob_attack(t, target);
        if (t.row != kNone) t.g.mob_play_sound(t.row, gen::sound::kEntityFoxBite, 1.0f, 1.0f);
    }

    // ------------------------------------------------------------------------ SleepGoal, PerchAndSearchGoal

    // canSleep: once its countdown is over, by day, under a roof, with nobody about. ("&& !isInPowderSnow" is always so: a tick
    // begins with it false, and the blocks say it behind the thought.)
    static bool can_sleep(T& t) {
        i32& countdown = own_of(t.mind).sleep_in;
        if (countdown > 0) {
            --countdown;
            return false;
        }
        return t.g.bright_outside() && has_shelter(t) && !alertable(t);
    }
    static bool sleep_can_use(T& t, const Row&, void*) {
        const phys::Steer& s = t.mind.steer;
        if (s.xxa != 0.0f || s.yya != 0.0f || s.zza != 0.0f) return false;
        return can_sleep(t) || is(t.g, t.row, fox::kSleeps);
    }
    static bool sleep_can_continue(T& t, const Row&, void*) { return can_sleep(t); }
    static void sleep_start(T& t, const Row&, void*) {
        set(t.g, t.row, fox::kSits | fox::kCrouches | fox::kInterested, false);
        t.mind.steer.jumping = false;  // setJumping(false)
        set(t.g, t.row, fox::kSleeps, true);
        ai::nav_stop(t.way().nav, t.env.pool);
        ai::set_wanted_position(t.way(), t.self.x, t.self.y, t.self.z, 0.0);
    }
    static void sleep_stop(T& t, const Row&, void*) {
        own_of(t.mind).sleep_in = static_cast<i32>(t.next_int(static_cast<u32>(fox::kNapWait)));
        clear_states(t.g, t.row);
    }

    static bool perch_can_use(T& t, const Row&, void*) {
        Game& g = t.g;
        return g.last_hurt_by_mob(t.row) == kNone && t.next_float() < 0.02f &&
               !is(g, t.row, fox::kSleeps | fox::kPounces | fox::kCrouches) && g.target_of(t.row, t.mind) == kNone &&
               t.way().nav.done() && !alertable(t);
    }
    static bool perch_can_continue(T&, const Row&, void* state) { return static_cast<PerchState*>(state)->looks_left > 0; }
    static void perch_start(T& t, const Row&, void* state) {
        PerchState& s = *static_cast<PerchState*>(state);
        reset_look(t, s);
        s.looks_left = 2 + static_cast<i32>(t.next_int(3));
        set(t.g, t.row, fox::kSits, true);
        ai::nav_stop(t.way().nav, t.env.pool);
    }
    static void perch_stop(T& t, const Row&, void*) { set(t.g, t.row, fox::kSits, false); }
    static void perch_tick(T& t, const Row&, void* state) {
        PerchState& s = *static_cast<PerchState*>(state);
        if (--s.look_time <= 0) {
            --s.looks_left;
            reset_look(t, s);
        }
        ai::set_look_at(t.mind, t.self.x + s.rel_x, t.self.eye_y(), t.self.z + s.rel_z, static_cast<float>(t.self.max_head_y),
                        static_cast<float>(t.self.max_head_x));
    }
    static void reset_look(T& t, PerchState& s) {
        const double angle = 6.283185307179586 * t.next_double();
        s.rel_x = std::cos(angle), s.rel_z = std::sin(angle);
        s.look_time = ai::adjusted_tick_delay(80 + static_cast<i32>(t.next_int(20)), false);
    }

    // ------------------------------------------------------------------------ FoxFollowParentGoal, FoxStrollThroughVillageGoal

    static bool follow_can_use(T& t, const Row& row, void* state) {
        return at_peace(t) && Goals::follow_parent_can_use(t, row, state);
    }
    static bool follow_can_continue(T& t, const Row& row, void* state) {
        return at_peace(t) && Goals::follow_parent_can_continue(t, row, state);
    }
    static void follow_start(T& t, const Row& row, void* state) {
        clear_states(t.g, t.row);
        Goals::follow_parent_start(t, row, state);
    }

    // canFoxMove
    static bool may_stroll(T& t) {
        return !is(t.g, t.row, fox::kSleeps | fox::kSits | fox::kDefends) && t.g.target_of(t.row, t.mind) == kNone;
    }
    // StrollThroughVillageGoal.canUse, within six sections of a village and not by day: "LandRandomPos.getPos(mob, 15, 7, p ->
    // (double)(-level.sectionsToVillage(SectionPos.of(p))))", so of ten places the one nearest to it.
    static bool village_can_use(T& t, const Row& row, void* state) {
        VillageState& s = *static_cast<VillageState*>(state);
        Game& g = t.g;
        if (Goals::steered(t) || g.bright_outside()) return false;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(row.n))) != 0) return false;
        if (!g.close_to_village(block_of(t.self), 6)) return false;
        ai::PosAsk ask = Goals::pos_ask(t);
        ask.value = [](void* ctx, BlockPos p) { return static_cast<float>(-static_cast<T*>(ctx)->g.sections_to_village(p)); };
        double at[3];
        s.some = ai::land_random_pos(ask, 15, 7, at);
        if (s.some) s.wanted = {floor_int(at[0]), floor_int(at[1]), floor_int(at[2])};
        return s.some && may_stroll(t);
    }
    static bool village_can_continue(T& t, const Row&, void* state) {
        const VillageState& s = *static_cast<const VillageState*>(state);
        const ai::Nav& nav = t.way().nav;
        return s.some && !nav.done() && nav.has_target && nav.target == s.wanted && may_stroll(t);
    }
    // tick: ten blocks at a time towards it, on the ground of whatever column that is in; and if there is no way there, anywhere.
    static void village_tick(T& t, const Row&, void* state) {
        const VillageState& s = *static_cast<const VillageState*>(state);
        if (!s.some || !t.way().nav.done()) return;
        const double x = s.wanted.x + 0.5, y = static_cast<double>(s.wanted.y), z = s.wanted.z + 0.5;
        if (distance_sqr(t.self, x, y + 0.5, z) < 100.0) return;  // "wantedPos.closerToCenterThan(mob.position(), 10.0)"
        const double self[3] = {t.self.x, t.self.y, t.self.z}, wanted[3] = {x, y, z};
        double way[3], length = 0.0;
        for (u32 a = 0; a < 3; ++a) way[a] = (self[a] - wanted[a]) * 0.4 + wanted[a] - self[a];
        for (const double v : way) length += v * v;
        length = std::sqrt(length);
        for (u32 a = 0; a < 3; ++a) way[a] = (length < 9.999999747378752E-6 ? 0.0 : way[a] / length) * 10.0 + self[a];
        if (goes_to(t, {floor_int(way[0]), floor_int(way[1]), floor_int(way[2])})) return;
        const BlockPos mob = block_of(t.self);  // moveRandomly
        const i32 dx = -8 + static_cast<i32>(t.next_int(16)), dz = -8 + static_cast<i32>(t.next_int(16));
        goes_to(t, {mob.x + dx, mob.y, mob.z + dz});
    }
    static bool goes_to(T& t, BlockPos column) {
        const BlockPos to = t.g.on_the_ground(column);
        return ai::nav_move_to(t.way(), t.goer(), t.env, static_cast<double>(to.x), static_cast<double>(to.y),
                               static_cast<double>(to.z), 1, 1.0);
    }

    // ------------------------------------------------------------------------ FoxEatBerriesGoal, FoxSearchForItemsGoal

    // isValidTarget: a berry bush with berries on it, or vines with any.
    static bool has_berries(world::BlockState s) {
        const world::BlockInfo& info = world::block_info_of(s);
        return info.kind == gen::block_kind::kBerryBush ? s - info.first_state >= 2 : Game::has_glow_berries(s);
    }
    // "super(fox, speedModifier, searchRange, verticalSearchRange)"; "acceptedDistance() { return 2.0; }",
    // "shouldRecalculatePath() { return tryTicks % 100 == 0; }".
    static constexpr BlockGoal kBerries{has_berries, nullptr, 12, 0, 2.0, 100};

    static bool berries_can_use(T& t, const Row& row, void* state) {
        return !is(t.g, t.row, fox::kSleeps) &&
               Goals::move_to_block_can_use(t, row.n, static_cast<EatBerriesState*>(state)->move, kBerries);
    }
    static bool berries_can_continue(T& t, const Row&, void* state) {
        return Goals::move_to_block_can_continue(t, static_cast<EatBerriesState*>(state)->move, kBerries);
    }
    static void berries_start(T& t, const Row& row, void* state) {
        EatBerriesState& s = *static_cast<EatBerriesState*>(state);
        s.waited = 0;
        set(t.g, t.row, fox::kSits, false);
        Goals::move_to_block_start(t, row.speed, s.move);
    }
    static void berries_tick(T& t, const Row& row, void* state) {
        EatBerriesState& s = *static_cast<EatBerriesState*>(state);
        if (s.move.reached) {
            if (s.waited >= 40)
                picks_berries(t, s.move.at);
            else
                ++s.waited;
        } else if (t.next_float() < 0.05f) {
            t.g.mob_play_sound(t.row, gen::sound::kEntityFoxSniff, 1.0f, 1.0f);
        }
        if (t.row != kNone) Goals::move_to_block_tick(t, row.speed, s.move, kBerries);
    }
    // onReachedTarget, pickSweetBerries, pickGlowBerry (CaveVines.use: whatever comes of the vines falls)
    static void picks_berries(T& t, BlockPos pos) {
        Game& g = t.g;
        if (!g.mob_griefing_) return;
        const world::BlockState state = g.world_.block(pos.x, pos.y, pos.z);
        const world::BlockInfo& info = world::block_info_of(state);
        if (info.kind == gen::block_kind::kBerryBush) {
            const u32 age = state - info.first_state;
            u32 count = 1 + g.random_int(2) + (age == 3 ? 1 : 0);
            if (g.equipment(t.row, eq::kMainhand).empty()) {
                g.equip_in_world(t.row, eq::kMainhand, ItemStack(gen::item::kSweetBerries, 1));
                --count;
            }
            if (count > 0) g.pop_resource(pos, ItemStack(gen::item::kSweetBerries, count));
            if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
            g.mob_play_sound(t.row, gen::sound::kBlockSweetBerryBushPickBerries, 1.0f, 1.0f);
            g.set_block(pos, static_cast<world::BlockState>(info.first_state + 1), Game::kUpdateClients);
            if ((t.row = g.ents_.by_slot(t.slot)) != kNone) g.game_event(events::kBlockChange, pos, t.row);
        } else if (has_berries(state)) {
            g.pick_berries(pos, state, t.row);
        }
        t.row = g.ents_.by_slot(t.slot);
    }

    static u32 item_about(T& t) {
        const world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        return t.g.first_item_in(t.slot, world::inflated(box, 8.0, 8.0, 8.0), nullptr);
    }
    // (It has no canContinueToUse: with every look it is one in five that it goes on.)
    static bool items_can_use(T& t, const Row&, void*) {
        Game& g = t.g;
        return g.equipment(t.row, eq::kMainhand).empty() && g.target_of(t.row, t.mind) == kNone &&
               g.last_hurt_by_mob(t.row) == kNone && can_move(g, t.row) &&
               t.next_int(static_cast<u32>(ai::reduced_tick_delay(10))) == 0 && item_about(t) != kNone;
    }
    static void items_go(T& t, const Row&, void*) {
        if (const u32 item = item_about(t); item != kNone)
            ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_at(t.g, item), kPicksUpSpeed);
    }
    static void items_tick(T& t, const Row& row, void* state) {
        if (t.g.equipment(t.row, eq::kMainhand).empty()) items_go(t, row, state);
    }

    static bool look_can_use(T& t, const Row& row, void* state) {
        return Goals::look_at_player_can_use(t, row, state) && !is(t.g, t.row, fox::kFaceplanted | fox::kInterested);
    }
    static bool look_can_continue(T& t, const Row& row, void* state) {
        return Goals::look_at_player_can_continue(t, row, state) && !is(t.g, t.row, fox::kFaceplanted | fox::kInterested);
    }

    // ------------------------------------------------------------------------ whom it is after

    // landTargetGoal, turtleEggTargetGoal, fishTargetGoal: those setTargetGoals has added - at their priorities of then.
    static bool hunts_can_use(T& t, const Row& row, void* state) {
        return static_cast<float>(own_of(t.mind).hunts) == row.f[0] && Goals::nearest_target_can_use(t, row, state);
    }

    // DefendTrustedTargetGoal: of the first it trusts who is there, whoever hurt that one last.
    static u32 trusted(T& t) {
        Game& g = t.g;
        Uuid of;
        for (const u32 data : {ed::fox::kTrustedId0, ed::fox::kTrustedId1}) {
            if (!g.ents_.shown_uuid(t.row, data, of)) continue;
            if (const u32 who = g.entity_with(of); who != kNone && g.living(who)) return who;
            if (g.others_.who(of) != nullptr) return kNone;
        }
        return kNone;
    }
    static bool defend_can_use(T& t, const Row& row, void* state) {
        TargetState& s = *static_cast<TargetState*>(state);
        Game& g = t.g;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(row.n))) != 0) return false;
        const u32 friend_ = trusted(t);
        if (friend_ == kNone || g.vitals_of(friend_).by_mob_tick == s.timestamp) return false;
        const u32 by = g.last_hurt_by_mob(friend_);
        s.target_mob = g.ents_.handle(friend_);  // trustedLastHurt, until it starts
        s.target = by == kNone ? 0 : g.ents_.handle(by);
        if (by == kNone) return false;
        // "canAttack(trustedLastHurtBy, targetConditions)": forCombat().range(getFollowDistance()) as its constructor had it - 32
        // blocks -, and of who has hurt somebody and is not trusted (TRUSTED_TARGET_SELECTOR, lambda 5).
        Game::Targeting how;
        how.combat = true, how.range = 32.0;
        return g.last_hurt_mob(by) != kNone && g.last_hurt_mob_tick(by) < java_add(g.tick_count(by), 600) &&
               !trusts(g, t.row, by) && g.can_target(t, by, how) && t.self.within_home(block_at(g, by));
    }
    static void defend_start(T& t, const Row& row, void* state) {
        TargetState& s = *static_cast<TargetState*>(state);
        Game& g = t.g;
        if (const u32 friend_ = g.ents_.resolve(s.target_mob); friend_ != kNone) s.timestamp = g.vitals_of(friend_).by_mob_tick;
        s.target_mob = 0;
        g.mob_play_sound(t.row, gen::sound::kEntityFoxAggro, 1.0f, 1.0f);
        set(g, t.row, fox::kDefends, true);
        set(g, t.row, fox::kSleeps, false);  // wakeUp
        Goals::nearest_target_start(t, row, state);
    }
};

using FoxCode = ClassCode<Fox>;

constinit const ClassHooks kHooksFox = {
    .before = FoxCode::before,
    .move_control = FoxCode::move_control,
    .look_control = FoxCode::look_control,
    .after = FoxCode::after,
    .ambient = FoxCode::ambient,
    .set_target = FoxCode::set_target,
    .drops_first = FoxCode::drops_first,
    .sleeps = FoxCode::sleeps,
    .made = FoxCode::made,
    .finalize = FoxCode::finalize,
    .equip = FoxCode::equip,
    .offspring = FoxCode::offspring,
    .born = FoxCode::born,
    .egg_used = FoxCode::egg_used,
    .loaded = FoxCode::loaded,
    .write = FoxCode::write,
    .eats = FoxCode::eats,
    .can_hold = FoxCode::can_hold,
    .pick_up = FoxCode::pick_up,
    .dispenser_slot = FoxCode::dispenser_slot,
};

bool kSelectFnFoxShuns(const Game::MobTick& t, u32 who) { return FoxCode::shuns(t, who); }
bool kSelectFnFoxShunsWild(const Game::MobTick& t, u32 who) { return FoxCode::shuns_wild(t, who); }
bool kSelectFnFoxAtPeace(const Game::MobTick& t, u32) { return FoxCode::at_peace(t); }

constinit const GoalOps kGoalOpsFoxFloat = {
    .can_use = FoxCode::float_can_use, .start = FoxCode::clears_start, .tick = Goals::float_tick, .made = Goals::float_made};
constinit const GoalOps kGoalOpsFaceplant = {.can_use = FoxCode::faceplant_can_use,
                                             .can_continue = FoxCode::faceplant_can_continue,
                                             .start = FoxCode::faceplant_start,
                                             .stop = FoxCode::faceplant_stop,
                                             .tick = FoxCode::faceplant_tick,
                                             .state_size = sizeof(FaceplantState)};
constinit const GoalOps kGoalOpsFoxPanic = {.can_use = FoxCode::panic_can_use,
                                            .can_continue = Goals::panic_can_continue,
                                            .start = Goals::panic_start,
                                            .stop = Goals::panic_stop,
                                            .state_size = sizeof(PanicState)};
constinit const GoalOps kGoalOpsFoxBreed = {.can_use = Goals::breed_can_use,
                                            .can_continue = Goals::breed_can_continue,
                                            .start = FoxCode::breed_start,
                                            .stop = Goals::breed_stop,
                                            .tick = Goals::breed_tick,
                                            .state_size = sizeof(BreedState)};
constinit const GoalOps kGoalOpsStalkPrey = {
    .can_use = FoxCode::stalk_can_use, .start = FoxCode::stalk_start, .stop = FoxCode::stalk_stop, .tick = FoxCode::stalk_tick};
constinit const GoalOps kGoalOpsFoxPounce = {.can_use = FoxCode::pounce_can_use,
                                             .can_continue = FoxCode::pounce_can_continue,
                                             .start = FoxCode::pounce_start,
                                             .stop = FoxCode::pounce_stop,
                                             .tick = FoxCode::pounce_tick};
constinit const GoalOps kGoalOpsSeekShelter = {.can_use = FoxCode::shelter_can_use,
                                               .can_continue = Goals::flee_sun_can_continue,
                                               .start = FoxCode::shelter_start,
                                               .state_size = sizeof(FleeSunState)};
constinit const GoalOps kGoalOpsFoxMeleeAttack = {.can_use = FoxCode::melee_can_use,
                                                  .can_continue = Goals::melee_can_continue,
                                                  .start = FoxCode::melee_start,
                                                  .stop = Goals::melee_stop,
                                                  .tick = FoxCode::melee_tick,
                                                  .state_size = sizeof(MeleeState)};
constinit const GoalOps kGoalOpsSleep = {.can_use = FoxCode::sleep_can_use,
                                         .can_continue = FoxCode::sleep_can_continue,
                                         .start = FoxCode::sleep_start,
                                         .stop = FoxCode::sleep_stop};
constinit const GoalOps kGoalOpsFoxFollowParent = {.can_use = FoxCode::follow_can_use,
                                                   .can_continue = FoxCode::follow_can_continue,
                                                   .start = FoxCode::follow_start,
                                                   .stop = Goals::follow_parent_stop,
                                                   .tick = Goals::follow_parent_tick,
                                                   .state_size = sizeof(FollowParentState)};
constinit const GoalOps kGoalOpsFoxStrollThroughVillage = {.can_use = FoxCode::village_can_use,
                                                           .can_continue = FoxCode::village_can_continue,
                                                           .start = FoxCode::clears_start,
                                                           .tick = FoxCode::village_tick,
                                                           .state_size = sizeof(VillageState)};
constinit const GoalOps kGoalOpsFoxEatBerries = {.can_use = FoxCode::berries_can_use,
                                                 .can_continue = FoxCode::berries_can_continue,
                                                 .start = FoxCode::berries_start,
                                                 .tick = FoxCode::berries_tick,
                                                 .state_size = sizeof(EatBerriesState)};
constinit const GoalOps kGoalOpsFoxSearchForItems = {
    .can_use = FoxCode::items_can_use, .start = FoxCode::items_go, .tick = FoxCode::items_tick};
constinit const GoalOps kGoalOpsFoxLookAtPlayer = {.can_use = FoxCode::look_can_use,
                                                   .can_continue = FoxCode::look_can_continue,
                                                   .start = Goals::look_at_player_start,
                                                   .stop = Goals::look_at_player_stop,
                                                   .tick = Goals::look_at_player_tick,
                                                   .state_size = sizeof(LookAtState)};
constinit const GoalOps kGoalOpsPerchAndSearch = {.can_use = FoxCode::perch_can_use,
                                                  .can_continue = FoxCode::perch_can_continue,
                                                  .start = FoxCode::perch_start,
                                                  .stop = FoxCode::perch_stop,
                                                  .tick = FoxCode::perch_tick,
                                                  .state_size = sizeof(PerchState)};
constinit const GoalOps kGoalOpsDefendTrustedTarget = {.can_use = FoxCode::defend_can_use,
                                                       .can_continue = Goals::target_can_continue,
                                                       .start = FoxCode::defend_start,
                                                       .stop = Goals::target_stop,
                                                       .state_size = sizeof(TargetState)};
constinit const GoalOps kGoalOpsFoxHunts = {.can_use = FoxCode::hunts_can_use,
                                            .can_continue = Goals::target_can_continue,
                                            .start = Goals::nearest_target_start,
                                            .stop = Goals::target_stop,
                                            .state_size = sizeof(TargetState)};

}  // namespace server
