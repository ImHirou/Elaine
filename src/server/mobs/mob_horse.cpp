// SPDX-License-Identifier: GPL-3.0-or-later
// Horses and their kin (net.minecraft.world.entity.animal.equine, 26.3): AbstractHorse, and the classes below it - Horse;
// AbstractChestedHorse, Donkey, Mule; SkeletonHorse, ZombieHorse; of Llama and TraderLlama what a horse has as well, the rest is
// mob_llama.cpp's - but a camel's own (mob_camel.cpp, mounts.cpp). Their goals are generated rows (gen_mobs.PORTED_MOBS); who
// sits on whom, who steers and where a rider sits is server/riding.cpp's. What is here, each function named for the method it
// follows:
//   AbstractHorse.finalizeSpawn, randomizeAttributes, generate..., setOffspringAttributes; finalizeSpawn, getBreedOffspring,
//     canMate of each class                                                what one is, as it is made and as it is born
//   RunAroundLikeCrazyGoal, RandomStandGoal                                 two goals of its own
//   aiStep, tick, setStanding, standIfPossible, makeMad, isImmobile         it mends, grazes, rears
//   hurtServer, dropEquipment                                               what is done to it (a fall: mob_camel.cpp)
//   mobInteract, fedFood, handleEating, eating, tameWithName, doPlayerRide  a hand, its food, whose it is
//   AbstractChestedHorse.equipChest, SkeletonHorse.mobInteract, ZombieHorse.interact, Llama.handleEating
//   SkeletonHorse.setTrap, SkeletonTrapGoal, ServerLevel.tickThunder        a skeleton horse that is a trap
//   tickRidden, addPassenger, canJump, handleStartJump                      somebody on it
//   openCustomInventoryScreen, HorseInventoryMenu, createInventory          its screen
//   addAdditionalSaveData, readAdditionalSaveData                           its tag
//
// A jump of a ridden horse is its rider's client's (executeRidersJump: "isLocalInstanceAuthoritative()"), and so is how fast it
// goes (getRiddenInput, getRiddenSpeed): what is a server's of a jump is the sound of it, and that it rears (handleStartJump) -
// as one does that is hit, ridden or not. Then its rider's client has it stand while it is on the ground (getRiddenInput:
// "onGround() && playerJumpPendingScale == 0.0f && isStanding() && !allowStandSliding").
//
// What is NOT here:
//   * the zombie that a zombie horse comes with (ZombieHorse.finalizeSpawn: NATURAL): server/mobs/jockeys.cpp;
//   * AbstractHorse.followMommy: of a young one whose tag says Bred - nothing else does - it makes a path to its mother, and
//     nobody follows it;
//   * an `Owner` that a tag gives by name (EntityReference.readWithOldOwnerConversion: files older than 1.16);
//   * what is a client's: the tail, the mouth, the head that goes down to the grass, the particles of taming.
#include "server/mobs/horses.hpp"

#include <algorithm>
#include <cmath>

#include "item/codec.hpp"
#include "item/equippable.hpp"
#include "item/tool.hpp"
#include "server/blocks/enchanting.hpp"
#include "server/mobs/equipment.hpp"
#include "server/mobs/goals.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/records/criteria.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = proto::gen::attribute;
namespace entity_type = proto::gen::entity_type;
namespace equip = item::equip;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kGrazingTicks = 50;     // "++eatingCounter > 50"
constexpr i32 kMouthTicks = 30;       // "++mouthCounter > 30"
constexpr i32 kStandingTicks = 20;    // standIfPossible: "setStanding(20)"
constexpr i32 kStandInterval = 400;   // getAmbientStandInterval: getAmbientSoundInterval
constexpr u8 kEventTamingFailed = 6;  // EntityEvent.TAMING_FAILED: the smoke
constexpr u8 kEventTamingSucceeded = 7;
constexpr float kGuaranteedDrop = 2.0f;  // DropChances.PRESERVE_ITEM_DROP_CHANCE: Mob.setGuaranteedDrop

// getAngrySound, getEatingSound and playJumpSound, of a class - nought: null, or it has none.
struct Voice {
    u32 angry = 0, eats = 0, jumps = snd::kEntityHorseJump;
};
Voice voice_of(u32 type, bool young) {
    switch (type) {
        case entity_type::kHorse:
            if (young) return {snd::kEntityBabyHorseAngry, snd::kEntityBabyHorseEat};
            return {snd::kEntityHorseAngry, snd::kEntityHorseEat};
        case entity_type::kDonkey: return {snd::kEntityDonkeyAngry, snd::kEntityDonkeyEat, snd::kEntityDonkeyJump};
        case entity_type::kMule: return {snd::kEntityMuleAngry, snd::kEntityMuleEat, snd::kEntityMuleJump};
        case entity_type::kZombieHorse: return {snd::kEntityZombieHorseAngry, snd::kEntityZombieHorseEat};
        case entity_type::kLlama:
        case entity_type::kTraderLlama: return {snd::kEntityLlamaAngry, snd::kEntityLlamaEat};
        default: return {};
    }
}

// What a food is worth to one that eats it (handleEating): the health it mends, the seconds a young one grows by, how much better
// its temper is for it - and whether one that is tame falls in love.
struct Meal {
    unsigned item;
    float heals;
    i32 grows, temper;
    bool loves;
};
constexpr Meal kMeals[] = {// AbstractHorse's
                           {it::kWheat, 2.0f, 20, 3, false},
                           {it::kSugar, 1.0f, 30, 3, false},
                           {it::kHayBlock, 20.0f, 180, 0, false},
                           {it::kApple, 3.0f, 60, 3, false},
                           {it::kRedMushroom, 3.0f, 0, 3, false},
                           {it::kCarrot, 3.0f, 60, 3, false},
                           {it::kGoldenCarrot, 4.0f, 60, 5, true},
                           {it::kGoldenApple, 10.0f, 240, 10, true},
                           {it::kEnchantedGoldenApple, 10.0f, 240, 10, true}};
constexpr Meal kLlamaMeals[] = {{it::kWheat, 2.0f, 10, 3, false}, {it::kHayBlock, 10.0f, 90, 6, true}};

const Meal* meal_of(u32 type, u32 item) {
    const std::span<const Meal> meals =
        entity::is_llama(type) ? std::span<const Meal>(kLlamaMeals) : std::span<const Meal>(kMeals);
    for (const Meal& m : meals)
        if (m.item == item) return &m;
    return nullptr;
}

// Animal.isFood, of its class's tag.
bool is_food(u32 type, const ItemStack& stack) { return mobs::wants(mobs::kMobs[mobs::kMobOf[type]].food, stack.item()); }

// getMaxTemper
constexpr i32 max_temper(u32 type) { return entity::is_llama(type) ? 30 : 100; }

// AbstractHorse.canPerformRearing: "return true" - but a llama's and a camel's.
constexpr bool rears(u32 type) { return !entity::is_llama(type) && !entity::is_camel(type); }

// The fields of its two goals.
struct RunCrazyState {
    double pos[3];  // posX, posY, posZ
};
struct RandomStandState {
    i32 looks;  // nextStand, which begins at minus the interval (resetStandInterval): how far it is above that
};

HorseOwn* own_of(ai::Mind* m) {
    return m && is_a(*m, mobs::kClassAbstractHorse) ? &own<HorseOwn>(*m, mobs::kClassAbstractHorse) : nullptr;
}

}  // namespace

const u16 Goals::kRunCrazyState = sizeof(RunCrazyState);
const u16 Goals::kRandomStandState = sizeof(RandomStandState);

// ---------------------------------------------------------------------------- what one is, as it is made

void Game::horse_made(u32) {}

void Game::horse_gone(u32 slot) {
    close_mount_menus(slot);  // (...of one that carries nothing: what it carried is gone by now - hold_gone)
}

// AbstractHorse.finalizeSpawn, and Horse's and Llama's before it (a llama's: how much it carries, too): a coat - the first one's
// of its herd, or one of seven -, markings of its own, and what it is made of (randomizeAttributes). Of a herd of horses one in
// twenty is young behind the first
// ("super(true)", HorseGroupData), of the others one in five ("new AgeableMobGroupData(0.2f)"): that is drawn behind this, where
// it is of every animal (finalize_animal).
void Game::finalize_horse(u32 row, SpawnGroup& group) {
    const u32 type = ents_.type[row];
    if (type == entity_type::kHorse) {
        if (group.coat < 0) {  // "groupData instanceof HorseGroupData" - else a new one
            group = {};
            group.kind = SpawnGroup::kAgeable;
            group.coat = static_cast<i16>(random_int(horses::kVariants));  // "Util.getRandom(Variant.values(), random)"
        }
        ents_.set_horse_variant(row, horses::coat_of(group.coat, static_cast<i32>(random_int(horses::kMarkings))));
    }
    if (entity::is_llama(type)) {
        ents_.set_llama_strength(
            row, horses::random_strength([this](i32 n) { return static_cast<i32>(random_int(static_cast<u32>(n))); },
                                         [this] { return random_float(); }));
        if (group.coat < 0) {  // "groupData instanceof LlamaGroupData" - else a new one, a trader's as well
            group = {};
            group.kind = SpawnGroup::kAgeable;
            group.coat = static_cast<i16>(random_int(horses::kLlamaVariants));
        }
        ents_.set_horse_variant(row, group.coat);
    }
    if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kAgeable, group.baby_chance = 0.2f;
    randomize_horse(row);
}

// randomizeAttributes, of its class.
void Game::randomize_horse(u32 row) {
    const auto set = [&](u32 a, double v) {
        change_attribute(row, a, [&](entity::Attributes& at, u32 s) { at.set_base(s, a, v); });
    };
    const auto next_int = [this](i32 bound) { return static_cast<i32>(random_int(static_cast<u32>(bound))); };
    const auto next_double = [this] { return random_double(); };
    switch (ents_.type[row]) {
        case entity_type::kHorse:
            set(attr::kMaxHealth, static_cast<double>(horses::generate_max_health(next_int)));
            set(attr::kMovementSpeed, horses::generate_speed(next_double));
            set(attr::kJumpStrength, horses::generate_jump_strength(next_double));
            break;
        case entity_type::kDonkey:
        case entity_type::kMule:
        case entity_type::kLlama:
        case entity_type::kTraderLlama:  // AbstractChestedHorse's
            set(attr::kMaxHealth, static_cast<double>(horses::generate_max_health(next_int)));
            break;
        case entity_type::kSkeletonHorse: set(attr::kJumpStrength, horses::generate_jump_strength(next_double)); break;
        case entity_type::kZombieHorse:
            set(attr::kJumpStrength, horses::generate_zombie_jump_strength(next_double));
            set(attr::kMovementSpeed, horses::generate_zombie_speed(next_double));
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------- ...and as it is born

// Animal.canMate, by the classes of the two alone - `other` is another than itself; what is asked of each is can_parent.
// (Horse's and Donkey's: "partner instanceof Donkey || partner instanceof Horse"; Llama's: "partner instanceof Llama", of those
// of its own class that its BreedGoal looks through; AbstractHorse's, which is a mule's and that of the dead ones: "return
// false".)
bool Game::may_mate(u32 type, u32 other) {
    if (LIKELY(!entity::is_horse(type)) || entity::is_camel(type)) return type == other;
    if (entity::is_llama(type)) return same_class(type, other);
    const auto of_two = [](u32 t) { return t == entity_type::kHorse || t == entity_type::kDonkey; };
    return of_two(type) && of_two(other);
}
// "level.getEntitiesOfClass(animal.getClass(), ...)": of its class, or of one below it - which a trader's llama is of a llama.
bool Game::same_class(u32 type, u32 other) {
    return type == other || (type == entity_type::kLlama && other == entity_type::kTraderLlama);
}

// AbstractHorse.canParent, but for "isInLove()", which whoever asks has asked of both: nobody's mount and no passenger, tamed - a
// camel is, whatever its flag says (Camel.isTamed: "return true") -, grown, and in full health.
bool Game::can_parent(u32 row) const {
    if (is_vehicle(row) || is_passenger(row)) return false;
    if (!entity::is_camel(ents_.type[row]) && !ents_.horse_flag(row, entity::horse::kTame)) return false;
    return age_of(row) >= 0 && !(health(row) < max_health(row));
}

// Which of its kind getBreedOffspring makes of the two (mobs::kNoOffspring: none).
u32 Game::horse_offspring_type(u32 row, u32 partner) const {
    const u32 type = ents_.type[row], with = ents_.type[partner];
    if ((type == entity_type::kHorse && with == entity_type::kDonkey) ||
        (type == entity_type::kDonkey && with == entity_type::kHorse))
        return entity_type::kMule;
    return mobs::kMobs[mobs::kMobOf[type]].offspring;
}

// Horse.getBreedOffspring, and Donkey's: of two horses the coat of the one four times in nine, of the other as often, else any
// - and the markings two times in five, two, any -; then the three attributes, of what both of them are (setOffspringAttributes).
void Game::horse_offspring(u32 row, u32 partner, Offspring& young) {
    const u32 type = ents_.type[row], with = ents_.type[partner];
    if (type != entity_type::kHorse && type != entity_type::kDonkey && !entity::is_llama(type)) return;
    if (type == entity_type::kHorse && with == entity_type::kHorse) {
        const auto coat = [&](u32 of) {
            const entity::Cold* c = ents_.cold(of);
            return c ? c->horse_variant : 0;
        };
        const i32 mine = coat(row), theirs = coat(partner);
        const u32 skin = random_int(9);
        const i32 variant = horses::variant_of(skin < 4   ? mine
                                               : skin < 8 ? theirs
                                                          : static_cast<i32>(random_int(horses::kVariants)));
        const u32 marked = random_int(5);
        const i32 markings = marked < 2   ? horses::markings_of(mine)
                             : marked < 4 ? horses::markings_of(theirs)
                                          : static_cast<i32>(random_int(horses::kMarkings));
        young.coat = horses::coat_of(variant, markings);
    }
    const auto next_double = [this] { return random_double(); };
    const entity::Attributes& at = ents_.attrs;
    const u32 a = ents_.slot[row], b = ents_.slot[partner];
    const auto trait = [&](u32 attribute, horses::Range range) {
        return horses::offspring_attribute(at.base(a, attribute), at.base(b, attribute), range, next_double);
    };
    young.traits[0] = trait(attr::kMaxHealth, horses::health_range());
    young.traits[1] = trait(attr::kJumpStrength, horses::jump_range());
    young.traits[2] = trait(attr::kMovementSpeed, horses::speed_range());
    young.has_traits = true;
    // Llama.getBreedOffspring, behind it: as strong as one of the two, or nearly, and the coat of either.
    if (entity::is_llama(type)) {
        young.strength = static_cast<u8>(horses::offspring_strength(
            ents_.llama_strength(row), ents_.llama_strength(partner),
            [this](i32 n) { return static_cast<i32>(random_int(static_cast<u32>(std::max(n, 1)))); },
            [this] { return random_float(); }));
        const entity::Cold* c = ents_.cold(random_int(2) != 0 ? row : partner);  // nextBoolean
        young.coat = c ? c->horse_variant : 0;
    }
}

// ...and the young one is made of it (spawn_offspring).
void Game::horse_born(u32 row, const Offspring& young) {
    if (young.coat) ents_.set_horse_variant(row, young.coat);
    if (young.strength) ents_.set_llama_strength(row, young.strength);
    if (ents_.type[row] == entity_type::kTraderLlama)  // TraderLlama.makeNewLlama: "setPersistenceRequired()"
        ents_.make_cold(row).bits |= entity::cold::kPersistent;
    if (!young.has_traits) return;
    static constexpr u32 kTraits[3] = {attr::kMaxHealth, attr::kJumpStrength, attr::kMovementSpeed};
    for (u32 i = 0; i < 3; ++i)
        change_attribute(row, kTraits[i], [&](entity::Attributes& at, u32 s) { at.set_base(s, kTraits[i], young.traits[i]); });
}

// ---------------------------------------------------------------------------- its own goals

// RunAroundLikeCrazyGoal: one that is not tame runs with whoever sits on it.
bool Goals::run_crazy_can_use(T& t, const Row&, void* state) {
    Game& g = t.g;
    if (LIKELY(!g.is_vehicle(t.row)) || g.ents_.horse_flag(t.row, entity::horse::kTame)) return false;
    // ZombieHorse.isMobControlled: "getFirstPassenger() instanceof Mob" - of the others: "return false"
    if (t.mind.type == entity_type::kZombieHorse && entity_type::kInfo[g.ents_.type[g.first_passenger(t.row)]].mob) return false;
    return ai::default_random_pos(pos_ask(t), 5, 4, static_cast<RunCrazyState*>(state)->pos);
}

void Goals::run_crazy_start(T& t, const Row& row, void* state) {
    const RunCrazyState& s = *static_cast<RunCrazyState*>(state);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.pos[0], s.pos[1], s.pos[2], 1, row.speed);
}

bool Goals::run_crazy_can_continue(T& t, const Row&, void*) {
    Game& g = t.g;
    return !g.ents_.horse_flag(t.row, entity::horse::kTame) && !t.way().nav.done() && g.is_vehicle(t.row);
}

// Of its looks one in twenty-five settles it: it takes to a player as likely as its temper is good, or it is five points better
// and throws them - and whatever else sits on it, always.
void Goals::run_crazy_tick(T& t, const Row& row, void*) {
    Game& g = t.g;
    if (g.ents_.horse_flag(t.row, entity::horse::kTame)) return;
    const i32 delay = ai::adjusted_tick_delay(50, (row.bits & mobs::kRowEveryTick) != 0);
    if (t.next_int(static_cast<u32>(delay)) != 0) return;
    const u32 rider = g.first_passenger(t.row);
    if (rider == kNone) return;
    if (rider < g.players_.size()) {
        const entity::Cold* c = g.ents_.cold(t.row);
        const i32 temper = c ? c->temper : 0;
        if (static_cast<i32>(t.next_int(static_cast<u32>(max_temper(t.mind.type)))) < temper) return g.tame_horse(t.row, rider);
        g.modify_temper(t.row, 5);
    }
    g.eject_passengers(t.row);
    if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
    g.make_mad(t.row);
    g.entity_event(t.row, kEventTamingFailed);
}

// RandomStandGoal: the longer ago it last might have, the likelier it rears - and when it might, one time in ten it does.
bool Goals::random_stand_can_use(T& t, const Row&, void* state) {
    RandomStandState& s = *static_cast<RandomStandState*>(state);
    const i32 next = ++s.looks - kStandInterval;
    if (LIKELY(next <= 0) || static_cast<i32>(t.next_int(1000)) >= next) return false;
    s.looks = 0;  // resetStandInterval
    return !t.g.horse_immobile(t.row) && t.next_int(10) == 0;
}

bool Goals::random_stand_can_continue(T&, const Row&, void*) { return false; }

void Goals::random_stand_start(T& t, const Row&, void*) {
    Game& g = t.g;
    g.stand_if_possible(t.row);
    // "playSound(getAmbientStandSound())", which is getAmbientSound - and not makeSound: as loud and as high as it is.
    if (const u32 sound = g.horse_voice(t.row, t.type.ambient_sound); sound != mobs::kNoSound)
        g.mob_play_sound(t.row, sound, 1.0f, 1.0f);
}

// ---------------------------------------------------------------------------- what it does

// getAmbientSound: `sound`, its class's - and of a foal another, and of a skeleton horse whose eyes are under water.
u32 Game::horse_voice(u32 row, u32 sound) const {
    const u32 type = ents_.type[row];
    if (type == entity_type::kHorse && age_of(row) < 0) return snd::kEntityBabyHorseAmbient;
    if (type == entity_type::kSkeletonHorse && movers_[ents_.slot[row]].body.eyes_in_water)
        return snd::kEntitySkeletonHorseAmbientWater;
    return sound;
}

// AbstractHorse.isImmobile: "super.isImmobile() && isVehicle() && isSaddled() || isEating() || isStanding()" - one that grazes or
// stands wants nothing, and one that dies with nobody on it goes on wanting what it did, for its twenty ticks. (Llama.isImmobile:
// "isDeadOrDying() || isEating()".)
bool Game::horse_immobile(u32 row) const {
    if (UNLIKELY(entity::is_llama(ents_.type[row]))) return ents_.horse_flag(row, entity::horse::kEating) || dead_or_dying(row);
    if (ents_.horse_flag(row, entity::horse::kEating | entity::horse::kStanding)) return true;
    return UNLIKELY(dead_or_dying(row)) && is_vehicle(row) && saddled(row);
}

// standIfPossible, setStanding: "if (canPerformRearing() && (isEffectiveAi() || !level().isClientSide())) setStanding(20)" - on a
// server whoever can does, one that a player steers and one that does not think as well.
void Game::stand_if_possible(u32 row) {
    if (!rears(ents_.type[row])) return;
    ents_.set_horse_flag(row, entity::horse::kEating, false);
    ents_.set_horse_flag(row, entity::horse::kStanding, true);
    if (HorseOwn* h = own_of(mind_of(ents_.slot[row]))) h->stand_counter = kStandingTicks;
}

// clearStanding
void Game::clear_standing(u32 row) {
    ents_.set_horse_flag(row, entity::horse::kStanding, false);
    if (HorseOwn* h = own_of(mind_of(ents_.slot[row]))) h->stand_counter = 0;
}

// makeMad: it rears and is heard to be angry - unless it stands on its hind legs already.
void Game::make_mad(u32 row) {
    if (ents_.horse_flag(row, entity::horse::kStanding)) return;
    stand_if_possible(row);
    if (const u32 sound = voice_of(ents_.type[row], age_of(row) < 0).angry) make_sound(row, sound);
}

// modifyTemper: "Mth.clamp(getTemper() + amount, 0, getMaxTemper())"
void Game::modify_temper(u32 row, i32 amount) {
    entity::Cold& c = ents_.make_cold(row);
    c.temper = std::min(std::max(java_add(c.temper, amount), 0), max_temper(ents_.type[row]));
}

// tameWithName: whose it is, TAME_ANIMAL, and hearts.
void Game::tame_horse(u32 row, u32 pi) {
    if (HorseOwn* h = own_of(mind_of(ents_.slot[row]))) h->owner = ents_.uuid[pi], h->has_owner = true;
    ents_.set_horse_flag(row, entity::horse::kTame, true);
    Criteria::tame_animal(*this, pi, row);
    entity_event(row, kEventTamingSucceeded);
}

// AbstractHorse.aiStep, behind Animal's: it mends by a point on a draw in nine hundred, and begins to graze on one in
// three hundred where it stands on grass with nobody on it - for fifty ticks, in which it wants nothing (horse_immobile). Then
// what AbstractHorse.tick counts: its mouth shuts, it comes down again. (Llama.canEatGrass: "return false" - neither begins it to
// graze, nor does one that a tag has graze ever end.) Ahead of that a trap that nobody came to is gone, and a trader's llama.
void Game::horse_step(u32 row, ai::Mind& m) {
    HorseOwn& h = own<HorseOwn>(m, mobs::kClassAbstractHorse);
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    if (LIKELY(!dead_or_dying(row))) {
        if (UNLIKELY(random_int(900) == 0)) heal(row, 1.0f);
        const bool grazes = !entity::is_llama(type);
        if (grazes && !ents_.horse_flag(row, entity::horse::kEating) && !is_vehicle(row) && UNLIKELY(random_int(300) == 0)) {
            const world::BlockState below =
                world_.block(floor_int(ents_.x[row]), floor_int(ents_.y[row]) - 1, floor_int(ents_.z[row]));
            if (world::block_of(below) == world::block_of(gen::block::kGrassBlock))
                ents_.set_horse_flag(row, entity::horse::kEating, true);
        }
        if (grazes && ents_.horse_flag(row, entity::horse::kEating) && ++h.eating_counter > kGrazingTicks) {
            h.eating_counter = 0;
            ents_.set_horse_flag(row, entity::horse::kEating, false);
        }
    }
    if (UNLIKELY(type == entity_type::kTraderLlama)) {
        trader_llama_step(row, m);
        if (ents_.by_slot(slot) == kNone) return;
    } else if (UNLIKELY(type == entity_type::kSkeletonHorse)) {
        skeleton_trap_waits(row, m);
        if (ents_.by_slot(slot) == kNone) return;
    }
    if (UNLIKELY(h.mouth_counter > 0) && ++h.mouth_counter > kMouthTicks) {
        h.mouth_counter = 0;
        ents_.set_horse_flag(row, entity::horse::kOpenMouth, false);
    }
    if (UNLIKELY(h.stand_counter > 0) && --h.stand_counter <= 0) clear_standing(row);
    h.stand_anim_o = h.stand_anim;
    const bool stands = ents_.horse_flag(row, entity::horse::kStanding);
    if (UNLIKELY(stands || h.stand_anim > 0.0f)) h.stand_anim = horses::next_stand_anim(h.stand_anim, stands);
}

// SkeletonHorse.aiStep: "if (!isPersistenceRequired() && isTrap() && trapTime++ >= 18000) discard()"
void Game::skeleton_trap_waits(u32 row, ai::Mind& m) {
    SkeletonHorseOwn& s = own<SkeletonHorseOwn>(m, mobs::kClassSkeletonHorse);
    const entity::Cold* c = ents_.cold(row);
    if (LIKELY(!s.trap) || (c && (c->bits & entity::cold::kPersistent))) return;
    const i32 waited = s.trap_time;
    s.trap_time = java_add(waited, 1);
    if (waited >= horses::kTrapTicks) remove_entity(ents_.slot[row]);
}

// ...and whether a horse has anything that runs out by itself: a trap, and a trader's llama that nobody has made theirs.
bool Game::horse_under_way(u32 row, const ai::Mind& m) const {
    const u32 type = ents_.type[row];
    if (LIKELY(type != entity_type::kTraderLlama && type != entity_type::kSkeletonHorse)) return false;
    const entity::Cold* c = ents_.cold(row);
    if (c && (c->bits & entity::cold::kPersistent)) return false;
    if (type == entity_type::kSkeletonHorse) return own<SkeletonHorseOwn>(m, mobs::kClassSkeletonHorse).trap;
    return !ents_.horse_flag(row, entity::horse::kTame) && !(c && (c->bits & entity::cold::kAgeLocked));
}

// The step it takes with somebody on it, for what is heard of that (AbstractHorse.playStepSound: gallopSoundCounter); nought: it
// is heard to walk. "canGallop" is true of all but what may have a chest.
i32 Game::horse_gallops(u32 row) {
    if (LIKELY(!is_vehicle(row)) || entity::is_chested_horse(ents_.type[row]) || entity::is_camel(ents_.type[row])) return 0;
    HorseOwn* h = own_of(mind_of(ents_.slot[row]));
    if (!h) return 0;
    h->gallop_sounds = java_add(h->gallop_sounds, 1);
    return h->gallop_sounds;
}

// SkeletonHorse.getSwimSound, of one that stands on something: as playStepSound's count has it with somebody on it - of the third
// that is no gallop what it swims by (nought) - and a step in water else.
u32 Game::horse_wades(u32 row) {
    HorseOwn* const h = own_of(mind_of(ents_.slot[row]));
    if (!h || !is_vehicle(row)) return snd::kEntitySkeletonHorseStepWater;
    h->gallop_sounds = java_add(h->gallop_sounds, 1);
    if (h->gallop_sounds > 5) return h->gallop_sounds % 3 == 0 ? snd::kEntitySkeletonHorseGallopWater : 0;
    return snd::kEntitySkeletonHorseStepWater;
}

// ---------------------------------------------------------------------------- what is done to it

// AbstractHorse.hurtServer: of the blows that hurt it one in three has it rear.
bool Game::horse_hurt(u32 row, const DamageSource& source, float damage) {
    const entity::Handle self = ents_.handle(row);
    if (!hurt_living(row, source, damage)) return false;
    if (random_int(3) == 0 && (row = ents_.resolve(self)) != kNone) stand_if_possible(row);
    return true;
}

// AbstractHorse.dropEquipment, behind Mob's: what it carries lies where it died - of a young one as well, and whether mobs leave
// anything or not. ("EnchantmentHelper.has(itemStack, PREVENT_EQUIPMENT_DROP)": the curse of vanishing.)
// ...and AbstractChestedHorse's behind it: the chest itself, which it has no more.
void Game::horse_drops(u32 row) {
    const u32 slot = ents_.slot[row];
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const Hold* h = holds_.find(slot);
    for (u32 i = 0; h && i < h->size; ++i) {
        const ItemStack stack = h->items[i];
        if (stack.empty() || loot::never_drops(stack) || UNLIKELY(item::broken(stack))) continue;
        spawn_item(stack, x, y, z, 10);  // spawnAtLocation: setDefaultPickUpDelay
        h = holds_.find(slot);
    }
    if ((row = ents_.by_slot(slot)) == kNone || !ents_.mount_bit(row, entity::mount::kChest)) return;
    spawn_item(ItemStack(it::kChest, 1), x, y, z, 10);
    if ((row = ents_.by_slot(slot)) != kNone) ents_.set_mount_bit(row, entity::mount::kChest, false);
}

// ---------------------------------------------------------------------------- a hand

// AbstractHorse.handleEating: true: it took it. It falls in love if it may, mends, grows, and thinks better of who feeds it -
// which one that is tame does only of a food that was some other good to it - and is heard to eat, its mouth open. (Llama's: of
// what a llama eats, and its mouth stays as it is.)
bool Game::horse_eats(u32 row, u32 pi, u32 item) {
    const u32 type = ents_.type[row];
    const Meal* const meal = meal_of(type, item);
    if (!meal) return false;
    const bool tame = ents_.horse_flag(row, entity::horse::kTame);
    bool used = false;
    if (meal->loves && tame && age_of(row) == 0 && love_time(row) <= 0) {
        used = true;
        set_in_love(row, pi);
    }
    if (health(row) < max_health(row) && meal->heals > 0.0f) {
        heal(row, meal->heals);
        used = true;
    }
    if (const entity::Cold* c = ents_.cold(row);
        meal->grows > 0 && c && age_of(row) < 0 && !(c->bits & entity::cold::kAgeLocked)) {
        age_up(row, meal->grows, false);
        used = true;
    }
    if (meal->temper > 0 && (used || !tame)) {
        const entity::Cold* c = ents_.cold(row);
        if ((c ? c->temper : 0) < max_temper(type)) {
            modify_temper(row, meal->temper);
            used = true;
        }
    }
    if (!used) return false;
    // eating(): openMouth, and the sound where it is.
    if (HorseOwn* h = own_of(mind_of(ents_.slot[row])); h && !entity::is_llama(type)) {
        h->mouth_counter = 1;
        ents_.set_horse_flag(row, entity::horse::kOpenMouth, true);
    }
    const u32 sound = voice_of(type, age_of(row) < 0).eats;
    if (const entity::Cold* c = ents_.cold(row); sound && !(c && (c->bits & entity::cold::kSilent)))
        mob_play_sound(row, sound, 1.0f, 1.0f + (random_float() - random_float()) * 0.2f);
    if (!entity::is_llama(type)) game_event_of(events::kEat, row);  // (Llama.handleEating, all its own, tells nobody)
    return true;
}

// mobInteract, of its class and of AbstractHorse. kPass: what is above them is asked - Animal's and AgeableMob's, of a young one
// and of one that somebody sits on; kFail: it answered "PASS", and they are not - what is in the hand still is (interact_on).
Game::Used Game::horse_interact(u32 pi, u32 row, u32 hand) {
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    if (mobs::kMobOf[type] == mobs::kNoMob) return Used::kPass;
    const Inventory& inv = players_[pi].menu.inv;
    const ItemStack held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];  // (a copy: the hand changes)
    const bool baby = age_of(row) < 0, ridden = is_vehicle(row);
    const bool tame = ents_.horse_flag(row, entity::horse::kTame);
    // SkeletonHorse.mobInteract: "if (!isTamed()) return PASS; return super.mobInteract(player, hand)" - AbstractHorse's, which
    // gives it nothing to eat. (A saddle goes on a wild one all the same: Player.interactOn has the stack do that.)
    // ZombieHorse.interact: whoever touches one has it stay ("setPersistenceRequired()").
    const bool bones = type == entity_type::kSkeletonHorse;
    if (bones && !tame) return Used::kFail;
    if (type == entity_type::kZombieHorse) ents_.make_cold(row).bits |= entity::cold::kPersistent;
    const bool looks_in = tame && !baby && players_[pi].shift;  // shouldOpenInventory: isSecondaryUseActive
    const bool dandelion =
        baby && type != entity_type::kZombieHorse &&
        (inv.selected_item().item() == it::kGoldenDandelion || inv.items[inv::kOffhand].item() == it::kGoldenDandelion);
    if (!bones && !ridden && !looks_in && !dandelion && !held.empty()) {
        if (is_food(type, held)) {  // fedFood
            if (!horse_eats(row, pi, held.item())) return Used::kFail;
            consume(pi, hand);
            return Used::kSuccessServer;
        }
        if (!tame) {
            make_mad(row);
            return Used::kSuccess;
        }
        // AbstractChestedHorse's: "if (!hasChest() && itemStack.is(Items.CHEST)) { equipChest(player, itemStack); return SUCCESS;
        // }"
        if (entity::is_chested_horse(type) && held.item() == it::kChest && !ents_.mount_bit(row, entity::mount::kChest)) {
            put_chest_on(pi, row, hand);
            return Used::kSuccess;
        }
    }
    // ---- AbstractHorse.mobInteract
    if (ridden || baby) return Used::kPass;
    if (looks_in) {
        open_horse_inventory(pi, row);
        return Used::kSuccess;
    }
    if (!held.empty()) {
        // "itemStack.interactLivingEntity(player, this, hand)": a saddle goes on (server/mobs/pickup.cpp)
        if (const Used used = equip_on_target(pi, row, hand); used != Used::kPass) return used;
        // "if (isEquippableInSlot(itemStack, BODY) && !isWearingBodyArmor())"
        if (held.equip_slot() == equip::kBody && can_use_slot(row, equip::kBody) && item::fits(held, type) &&
            !wears_rightly(row, equip::kBody)) {
            equip_in_world(row, equip::kBody, held.with_count(1));  // equipBodyArmor: "consumeAndReturn(1, player)"
            ents_.make_cold(ents_.by_slot(slot)).drop_chance[equip::kBody] = kGuaranteedDrop;
            consume(pi, hand);
            return Used::kSuccess;
        }
    }
    // doPlayerRide: it stops what it is at, the player looks where it does, and gets on. (TraderLlama's: not on one that a
    // wandering trader leads - and the click has done something all the same.)
    if (UNLIKELY(type == entity_type::kTraderLlama) && traders_lead(row) != kNone) return Used::kSuccess;
    ents_.set_horse_flag(row, entity::horse::kEating, false);
    clear_standing(row);
    ents_.yaw[pi] = ents_.yaw[row], ents_.pitch[pi] = ents_.pitch[row];
    start_riding(pi, row);
    return Used::kSuccess;
}

namespace {
// AbstractChestedHorse.getChestEquipSound
u32 chest_equip_sound(u32 type) {
    return type == entity_type::kMule ? snd::kEntityMuleChest
           : entity::is_llama(type)   ? snd::kEntityLlamaChest
                                      : snd::kEntityDonkeyChest;
}
}  // namespace

// AbstractChestedHorse.equipChest.
void Game::put_chest_on(u32 pi, u32 row, u32 hand) {
    ents_.set_mount_bit(row, entity::mount::kChest, true);
    mob_play_sound(row, chest_equip_sound(ents_.type[row]), 1.0f, (random_float() - random_float()) * 0.2f + 1.0f);
    consume(pi, hand);
    renew_hold(ents_.slot[row]);
}

// createInventory: another one, of as many places as it has now, with what the one before it held in those - and whoever looks
// into that one looks into nothing any more (hasInventoryChanged).
void Game::renew_hold(u32 slot) {
    close_mount_menus(slot);
    const u8 size = static_cast<u8>(mount_columns(ents_.by_slot(slot)) * 3);
    if (size == 0) return holds_.drop(slot);
    Hold& h = make_hold(slot, size);
    for (u32 i = size; i < Hold::kMost; ++i) h.items[i] = {};
}

// ---------------------------------------------------------------------------- somebody on it

// AbstractHorse.tickRidden, getRiddenRotation: it is turned as who steers it looks, and half as far up or down. And who does not
// have it go ahead has it begin anew to gallop: "ServerPlayer serverPlayer: Input input = serverPlayer.getLastClientInput(); if
// (!input.forward() || input.backward()) gallopSoundCounter = 0" - the client is who moves it (isLocalInstanceAuthoritative: no).
void Game::horse_ridden(u32 row, u32 driver) {
    turn_ridden(row, ents_.yaw[driver], ents_.pitch[driver] * 0.5f);
    if (driver >= players_.size()) return;
    const u8 keys = players_[driver].input;
    if ((keys & sb::PlayerInput::kForward) && !(keys & sb::PlayerInput::kBackward)) return;
    if (HorseOwn* const h = own_of(mind_of(ents_.slot[row]))) h->gallop_sounds = 0;
}

// AbstractHorse.addPassenger: "passenger.absSnapRotationTo(getViewYRot(0.0f), getViewXRot(0.0f))" - its head's, as that was when
// its last tick began (yHeadRotO), which of one that stands to be got on is what it is. One that has had no tick yet - it has
// just been made, or came with its chunk, and its rider with it - has none, whatever way it looks.
void Game::horse_boarded(u32 row, u32 rider) {
    ents_.yaw[rider] = tick_count(row) == 0 ? 0.0f : std::fmod(ents_.head_yaw[row], 360.0f);
    ents_.pitch[rider] = std::fmod(std::min(std::max(ents_.pitch[row], -90.0f), 90.0f), 360.0f);
}

float Game::horse_stand_anim(u32 row) const {
    const HorseOwn* h = own_of(mind_of(ents_.slot[row]));
    return h ? h->stand_anim_o : 0.0f;
}

// canJump: "isSaddled()".
bool Game::horse_jumps(u32 row) const { return saddled(row); }

// handleStartJump: "allowStandSliding = true; standIfPossible(); playJumpSound()". (How high is its client's: the power is asked
// for being any.)
void Game::horse_jump(u32 row, i32) {
    stand_if_possible(row);
    const bool wet = ents_.type[row] == entity_type::kSkeletonHorse && in_water(row);
    mob_play_sound(row, wet ? snd::kEntitySkeletonHorseJumpWater : voice_of(ents_.type[row], age_of(row) < 0).jumps, 0.4f, 1.0f);
}

void Game::horse_jump_ends(u32) {}  // handleStopJump: nothing

// ---------------------------------------------------------------------------- its screen

// getInventoryColumns: of three places each, what its chest holds - five, and of a llama as many as it is strong.
u32 Game::mount_columns(u32 row) const {
    if (!ents_.mount_bit(row, entity::mount::kChest)) return 0;
    return entity::is_llama(ents_.type[row]) ? static_cast<u32>(horses::strength_of(ents_.llama_strength(row))) : 5;
}

// openCustomInventoryScreen, ServerPlayer.openHorseInventory: of a tame one that nobody sits on, or this player does. (A camel's
// asks neither.)
void Game::open_horse_inventory(u32 pi, u32 row) {
    const u32 type = ents_.type[row];
    if (!entity::is_horse(type)) return;
    if (!entity::is_camel(type) && ((is_vehicle(row) && vehicle_of(pi) != row) || !ents_.horse_flag(row, entity::horse::kTame)))
        return;
    open_mount_screen(pi, row);
}

// ServerPlayer.openHorseInventory; and openNautilusInventory, which is the same but for whose menu it makes: a
// NautilusInventoryMenu has the two slots of a HorseInventoryMenu, in their places, and no chest behind them.
void Game::open_mount_screen(u32 pi, u32 row) {
    Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kInventory) close_menu(pi, true);
    p.container_counter = p.container_counter % 100 + 1;  // nextContainerCounter
    const u32 columns = mount_columns(row);
    send(pi, cb::MountScreenOpen{p.container_counter, columns, ents_.net_id(row)});
    p.menu.open(Menu::Kind::kMount, p.container_counter, columns);
    p.open_data[0] = p.open_data[1] = kNone;
    p.open_ender = false;
    p.open_entity = ents_.handle(row);
    send_menu(pi);
    dirty_[pi] |= kMenuDirty;  // (an open menu is looked at every tick: sync_menus)
}

// What a HorseInventoryMenu shows, of the one it was opened on: that is there for as long as the screen is (horse_gone).
void Game::mount_containers(const Player& p, Containers& c) {
    const u32 row = ents_.resolve(p.open_entity);
    if (Hold* h = holds_.find(ents_.slot[row])) c.chest[0] = h->items;
    c.worn = ents_.make_cold(row).worn;
    c.mount_type = ents_.type[row];
    c.mount_slots =
        static_cast<u8>(can_use_slot(row, equip::kSaddle) << equip::kSaddle | can_use_slot(row, equip::kBody) << equip::kBody);
}

// AbstractMountInventoryMenu.stillValid: "!hasInventoryChanged(mountContainer) && mountContainer.stillValid(player) &&
// mount.isAlive() && player.isWithinEntityInteractionRange(mount, 4.0)" - its inventory is another once it is given a chest
// (close_mount_menus), and a SimpleContainer is valid for everybody.
bool Game::mount_menu_valid(u32 pi) {
    const u32 row = ents_.resolve(players_[pi].open_entity);
    return row != kNone && alive(row) && within_entity_reach(pi, row, 4.0);
}

// Another stack lies in one of the two slots of what it wears: Mob.createEquipmentSlotContainer's setItem. ArmorSlot.setByPlayer
// says "owner.onEquipItem" before it, and setItemSlot says it again: what is put on is heard twice, and told of twice. Of what is
// taken by a click the first alone finds another stack there than there was: UNEQUIP, once.
void Game::mount_gear_changed(u32 pi, u32 slot, u32 how) {
    const Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kMount) return;
    const u32 row = ents_.resolve(p.open_entity);
    if (row == kNone) return;
    if (how == Effect::kGearOff) equip_heard(row, slot, {});
    if (how == Effect::kGearOn) {
        const ItemStack now = equipment(row, slot);
        equip_heard(row, slot, now);
        equip_heard(row, slot, now);
        keep_equipped(row, slot);
    }
    worn_pending_.push_back(ents_.handle(row));
    wake(ents_.slot[row]);
}

// Its inventory is another one, or it is gone: whoever looks into it says what changed one last time, and shuts it.
void Game::close_mount_menus(u32 slot) {
    const entity::Handle it = ents_.handle(ents_.by_slot(slot));
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].menu.kind() != Menu::Kind::kMount || players_[pi].open_entity != it) continue;
        tell_menu(pi);
        close_menu(pi, true);
    }
}

// EquipChestBehavior: onto the first that is tame of those in the block before it that live, may have one and
// have none (AbstractChestedHorse.getSlot(499): "setChest(true); createInventory()"), and heard, in the middle of that block.
bool Game::dispense_chest(proto::BlockPos front) {
    const world::Aabb box{
        {static_cast<double>(front.x), static_cast<double>(front.y), static_cast<double>(front.z)},
        {static_cast<double>(front.x) + 1.0, static_cast<double>(front.y) + 1.0, static_cast<double>(front.z) + 1.0}};
    std::vector<entity::Handle> found;
    living_in(box, found);
    for (const entity::Handle who : found) {
        const u32 row = ents_.resolve(who);
        if (!entity::is_chested_horse(ents_.type[row]) || !alive(row) || ents_.mount_bit(row, entity::mount::kChest) ||
            !ents_.horse_flag(row, entity::horse::kTame))
            continue;
        const u32 sound = chest_equip_sound(ents_.type[row]);
        ents_.set_mount_bit(row, entity::mount::kChest, true);
        renew_hold(ents_.slot[row]);
        play_sound(sound, cb::Sound::kSourceBlocks, front.x + 0.5, front.y + 0.5, front.z + 0.5, 1.0f,
                   (random_float() - random_float()) * 0.2f + 1.0f);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------- a trap

// SkeletonHorse.setTrap: "if (trap) goalSelector.addGoal(1, skeletonTrapGoal); else goalSelector.removeGoal(skeletonTrapGoal)".
void Game::set_trap(u32 row, bool on) {
    const u32 slot = ents_.slot[row];
    ai::Mind* m = mind_of(slot);
    if (!m || !is_a(*m, mobs::kClassSkeletonHorse)) return;
    SkeletonHorseOwn& o = own<SkeletonHorseOwn>(*m, mobs::kClassSkeletonHorse);
    if (o.trap == on) return;
    o.trap = on;
    const mobs::Mob& type = mobs::kMobs[mobs::kMobOf[m->type]];
    const u32 goal = type.goal_count - 1u;
    DCHECK(type.late == 1 && mobs::kRows[type.goals + goal].kind == mobs::kGoalSkeletonTrap);
    if (on) {
        m->absent &= ~(1u << goal);
        wake(slot);
        return;
    }
    MobTick t = tick_of(slot, row, *m, kind_of(slot, row));
    remove_goal(t, goal);
}

bool Goals::skeleton_trap_can_use(T& t, const Row&, void*) { return t.g.alive_player_within(t.self.x, t.self.y, t.self.z, 10.0); }

void Goals::skeleton_trap_tick(T& t, const Row&, void*) {
    t.g.spring_trap(t.slot);
    t.row = t.g.ents_.by_slot(t.slot);
}

// SkeletonTrapGoal.tick: it is a trap no more, but tame; a bolt that is only seen comes down on it, a skeleton sits on it, and
// three more of the kind are beside it, thrown apart.
void Game::spring_trap(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const float special = special_multiplier({floor_int(x), floor_int(y), floor_int(z)});
    const auto tame = [this](u32 of) {
        ents_.set_horse_flag(of, entity::horse::kTame, true);
        set_age(of, 0);
    };
    set_trap(row, false);
    tame(row);
    strike_lightning(x, y, z, kNone, true);
    const auto mount = [&](u32 horse) {
        const u32 rider = trap_rider(x, y, z, special);
        if (rider == kNone) return false;
        start_riding(ents_.by_slot(rider), ents_.by_slot(horse));
        return true;
    };
    if (!mount(slot)) return;
    // RandomSource.triangle(0.0, 1.1485)
    const auto thrown = [this] {
        const double a = random_double();
        return 0.0 + 1.1485 * (a - random_double());
    };
    for (u32 i = 0; i < 3; ++i) {
        if (UNLIKELY(ents_.full())) return;
        const u32 other = summon(entity_type::kSkeletonHorse, x, y, z, 0.0f);
        finalize_spawn(other, nullptr, SpawnReason::kOther);  // (TRIGGERED)
        entity::Cold& c = ents_.make_cold(ents_.by_slot(other));
        c.safe_until = 60, c.bits |= entity::cold::kPersistent;  // setInvulnerableTime
        tame(ents_.by_slot(other));
        if (!mount(other)) return remove_entity(other);
        const double vx = thrown(), vz = thrown();
        push(ents_.by_slot(other), vx, 0.0, vz);
    }
}

// SkeletonTrapGoal.createSkeleton: with a helmet of iron if it has nothing on its head, and what it holds and wears there
// enchanted, whatever it had of that. Its slot, or kNone: in peace there is no skeleton (EntityType.create: "if
// (!canSpawn(level)) return null"), and the trap is one tame horse by a bolt.
u32 Game::trap_rider(double x, double y, double z, float special) {
    if (!can_spawn(entity_type::kSkeleton) || UNLIKELY(ents_.full())) return kNone;
    const u32 slot = summon(entity_type::kSkeleton, x, y, z, 0.0f);
    finalize_spawn(slot, nullptr, SpawnReason::kOther);  // (TRIGGERED)
    u32 row = ents_.by_slot(slot);
    if (row == kNone) return kNone;
    entity::Cold& c = ents_.make_cold(row);
    c.safe_until = 60, c.bits |= entity::cold::kPersistent;  // setInvulnerableTime
    if (equipment(row, equip::kHead).empty()) set_mob_item(row, equip::kHead, ItemStack(it::kIronHelmet, 1));
    for (const u32 worn : {u32{equip::kMainhand}, u32{equip::kHead}}) {
        if ((row = ents_.by_slot(slot)) == kNone) return kNone;
        const ItemStack& had = equipment(row, worn);
        if (had.empty()) continue;
        ItemStack stack(had.item(), had.count());  // "set(ENCHANTMENTS, EMPTY)": what it was made with has nothing else
        enchant_by(packs::kMobSpawnEquipment, stack, special);
        set_mob_item(row, worn, std::move(stack));
    }
    return ents_.by_slot(slot) == kNone ? kNone : slot;
}

// EntityTypes.SKELETON_HORSE.create, "setTrap(true); setAge(0); setPos(...)", and into the level: its slot, or kNone. (It is not
// finalized: it jumps as high as its type.)
u32 Game::make_skeleton_trap(double x, double y, double z) {
    if (UNLIKELY(ents_.full())) return kNone;
    const u32 slot = summon(entity_type::kSkeletonHorse, x, y, z, 0.0f);
    set_trap(ents_.by_slot(slot), true);
    return slot;
}

// "getGameRules().get(SPAWN_MOBS) && random.nextDouble() < getCurrentDifficultyAt(pos).getEffectiveDifficulty() * 0.01 &&
// !getBlockState(pos.below()).is(BlockTags.LIGHTNING_RODS)" (By the option mobs.think no trap would ever spring: there is none.)
bool Game::skeleton_trap_at(proto::BlockPos pos, bool on_rod) {
    if (!spawn_mobs_ || !(random_double() < static_cast<double>(effective_difficulty(pos)) * 0.01) || on_rod || !has_.think)
        return false;
    make_skeleton_trap(static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z));
    return true;
}

// ---------------------------------------------------------------------------- its tag

// AbstractHorse.readAdditionalSaveData: "EatingHaystack", "Bred", "Temper", "Tame", "Owner"; Horse's: "Variant"; that of what may
// have a chest: "ChestedHorse", "Items"; SkeletonHorse's: "SkeletonTrap", "SkeletonTrapTime"; Llama's: "Strength", "Variant";
// TraderLlama's: "DespawnDelay". (A camel's own are read with its pose: entity_tags.cpp.)
void Game::read_horse_tag(u32 type, nbt::Tag tag, EntityTag& out) {
    if (entity::is_camel(type)) return;
    entity::Cold& c = out.cold;
    HorseTag& h = out.horse;
    c.horse = static_cast<u8>((bool_or(tag, "EatingHaystack", false) ? entity::horse::kEating : 0) |
                              (bool_or(tag, "Bred", false) ? entity::horse::kBred : 0) |
                              (bool_or(tag, "Tame", false) ? entity::horse::kTame : 0));
    c.temper = int_or(tag, "Temper", 0);
    h.has_owner = uuid_of(tag.get("Owner"), h.owner);
    if (type == entity_type::kHorse) c.horse_variant = int_or(tag, "Variant", 0);
    if (entity::is_llama(type)) {
        c.llama_strength = horses::strength_of(int_or(tag, "Strength", 0));
        c.horse_variant = horses::llama_variant_of(int_or(tag, "Variant", 0));
    }
    if (type == entity_type::kSkeletonHorse)
        h.trap = bool_or(tag, "SkeletonTrap", false), h.trap_time = int_or(tag, "SkeletonTrapTime", 0);
    if (type == entity_type::kTraderLlama) h.despawn_delay = int_or(tag, "DespawnDelay", horses::kTraderLlamaStays);
    if (!entity::is_chested_horse(type) || !bool_or(tag, "ChestedHorse", false)) return;
    c.mount |= entity::mount::kChest;
    const nbt::Tag items = tag.get("Items");
    if (items.type != nbt::kList) return;
    for (const nbt::Tag e : items.elements()) {
        if (e.type != nbt::kCompound) continue;
        const nbt::Tag at = e.get("Slot");  // ItemStackWithSlot: ExtraCodecs.UNSIGNED_BYTE, nought where there is none
        const i32 place = at.numeric() ? at.as_int() : 0;
        ItemStack stack;
        const item::Verdict r = item::stack_from_nbt(e, stack, true);
        h.unread |= r == item::Verdict::kUnsupported;
        if (r == item::Verdict::kOk && place >= 0 && place < static_cast<i32>(Hold::kMost))
            h.hold.items.emplace_back(static_cast<u8>(place), std::move(stack));
    }
}

void Game::take_horse_tag(u32 slot, HorseTag&& tag) {
    ai::Mind* const m = mind_of(slot);
    if (HorseOwn* h = own_of(m)) h->owner = tag.owner, h->has_owner = tag.has_owner;
    if (m && is_a(*m, mobs::kClassSkeletonHorse)) {
        set_trap(ents_.by_slot(slot), tag.trap);
        own<SkeletonHorseOwn>(*m, mobs::kClassSkeletonHorse).trap_time = tag.trap_time;
    }
    if (m && is_a(*m, mobs::kClassTraderLlama))
        own<TraderLlamaOwn>(*m, mobs::kClassTraderLlama).despawn_delay = tag.despawn_delay;
    if (!entity::is_chested_horse(ents_.type[ents_.by_slot(slot)])) return;
    renew_hold(slot);
    Hold* const h = holds_.find(slot);
    if (!h) return;
    for (auto& [at, stack] : tag.hold.items)
        if (at < h->size) h->items[at] = std::move(stack);
}

// addAdditionalSaveData. `all`: every key, as `/data get` shows them; else what is not as it is made.
void Game::write_horse_tag(u32 row, nbt::Writer& w, bool all) const {
    const u32 type = ents_.type[row];
    if (entity::is_camel(type)) return;  // (write_camel_tag)
    const entity::Cold* c = ents_.cold(row);
    const u8 flags = c ? c->horse : 0;
    const auto flag = [&](std::string_view name, bool is) {
        if (all || is) w.put_byte(name, is);
    };
    const auto number = [&](std::string_view name, i32 v) {
        if (all || v) w.put_int(name, v);
    };
    flag("EatingHaystack", (flags & entity::horse::kEating) != 0);
    flag("Bred", (flags & entity::horse::kBred) != 0);
    number("Temper", c ? c->temper : 0);
    flag("Tame", (flags & entity::horse::kTame) != 0);
    if (const HorseOwn* h = own_of(mind_of(ents_.slot[row])); h && h->has_owner) put_uuid(w, "Owner", h->owner);
    if (type == entity_type::kHorse || entity::is_llama(type)) number("Variant", c ? c->horse_variant : 0);
    const ai::Mind* const m = mind_of(ents_.slot[row]);
    if (entity::is_llama(type)) {
        // (A tag is read as one at the least, but a llama of which nothing else is kept has no tag to read.)
        const i32 strength = c ? c->llama_strength : 0;
        if (all || strength) w.put_int("Strength", strength);
    }
    if (m && is_a(*m, mobs::kClassSkeletonHorse)) {
        const SkeletonHorseOwn& s = own<SkeletonHorseOwn>(*m, mobs::kClassSkeletonHorse);
        flag("SkeletonTrap", s.trap);
        number("SkeletonTrapTime", s.trap_time);
    }
    if (m && is_a(*m, mobs::kClassTraderLlama)) {
        const i32 delay = own<TraderLlamaOwn>(*m, mobs::kClassTraderLlama).despawn_delay;
        if (all || delay != horses::kTraderLlamaStays) w.put_int("DespawnDelay", delay);
    }
    if (!entity::is_chested_horse(type)) return;
    const bool chest = c && (c->mount & entity::mount::kChest);
    flag("ChestedHorse", chest);
    if (!chest) return;
    const Hold* const h = holds_.find(ents_.slot[row]);
    u32 held = 0;
    for (u32 i = 0; h && i < h->size; ++i) held += !h->items[i].empty();
    w.begin_list("Items", held ? nbt::kCompound : nbt::kEnd, held);
    for (u32 i = 0; held && i < h->size; ++i) {
        if (h->items[i].empty()) continue;
        w.put_byte("Slot", static_cast<i8>(i));
        item::stack_to_nbt(h->items[i], w);
        w.end_compound();
    }
}

}  // namespace server
