// SPDX-License-Identifier: GPL-3.0-or-later
// Horses and their kin (net.minecraft.world.entity.animal.equine, 26.3): AbstractHorse, and the classes below it but a camel's
// own (mob_camel.cpp, mounts.cpp). Their goals are generated rows (gen_mobs.PORTED_MOBS); who sits on whom, who steers and where
// a rider sits is server/riding.cpp's. What is here, each function named for the method it follows:
//   AbstractHorse.finalizeSpawn, randomizeAttributes, generate..., setOffspringAttributes; Horse.finalizeSpawn,
//     getBreedOffspring, canMate                                           what one is, as it is made and as it is born
//   RunAroundLikeCrazyGoal, RandomStandGoal                                 two goals of its own
//   aiStep, tick, setStanding, standIfPossible, makeMad, isImmobile         it mends, grazes, rears
//   hurtServer, dropEquipment                                               what is done to it (a fall: mob_camel.cpp)
//   mobInteract, fedFood, handleEating, eating, tameWithName, doPlayerRide  a hand, its food, whose it is
//   tickRidden, addPassenger, canJump, handleStartJump                      somebody on it
//   openCustomInventoryScreen, HorseInventoryMenu, createInventory          its screen
//   addAdditionalSaveData, readAdditionalSaveData                           its tag
//
// A jump of a ridden horse is its rider's client's (executeRidersJump: "isLocalInstanceAuthoritative()"), and so is how fast it
// goes (getRiddenInput, getRiddenSpeed): what is a server's of a jump is the sound of it. And while a player steers one it is no
// "effective AI" here (Mob.isEffectiveAi), so that a jump and a blow do not have it rear for those who watch.
//
// What is NOT here:
//   * leashes, all of it (onElasticLeashPull, supportQuadLeash, getQuadLeashOffsets);
//   * AbstractHorse.followMommy: of a young one whose tag says Bred - nothing else does - it makes a path to its mother, and
//     nobody follows it;
//   * an `Owner` that a tag gives by name (EntityReference.readWithOldOwnerConversion: files older than 1.16);
//   * /item and /loot into what one wears and carries (AbstractHorse.getSlot);
//   * the criterion of who tames one (CriteriaTriggers.TAME_ANIMAL), the game events (nothing listens), and what is a client's:
//     the tail, the mouth, the head that goes down to the grass, the particles of taming.
#include "server/mobs/horses.hpp"

#include <algorithm>
#include <cmath>

#include "server/mobs/goals.hpp"
#include "server/mobs/pickup.hpp"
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

const Meal* meal_of(u32 item) {
    for (const Meal& m : kMeals)
        if (m.item == item) return &m;
    return nullptr;
}

// Animal.isFood, of its class's tag.
bool is_food(u32 type, const ItemStack& stack) {
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
    for (u32 i = 0; i < mob.food_count; ++i)
        if (mobs::kItems[mob.food + i] == stack.item()) return true;
    return false;
}

// getMaxTemper
constexpr i32 kMaxTemper = 100;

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

// AbstractHorse.finalizeSpawn, and Horse's before it: a coat - the first one's of its herd, or one of seven -, markings of its
// own, and what it is made of (randomizeAttributes). Of a herd of horses one in twenty is young behind the first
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
        default: break;
    }
}

// ---------------------------------------------------------------------------- ...and as it is born

// Animal.canMate, by the classes of the two alone - `other` is another than itself; what is asked of each is can_parent.
// (Horse's and Donkey's: "partner instanceof Donkey || partner instanceof Horse"; AbstractHorse's, which is a mule's and that of
// the dead ones: "return false".)
bool Game::may_mate(u32 type, u32 other) {
    if (LIKELY(!entity::is_horse(type)) || entity::is_camel(type)) return type == other;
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
    if (type != entity_type::kHorse && type != entity_type::kDonkey) return;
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
}

// ...and the young one is made of it (spawn_offspring).
void Game::horse_born(u32 row, const Offspring& young) {
    if (young.coat) ents_.set_horse_variant(row, young.coat);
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
    return ai::default_random_pos(pos_ask(t), 5, 4, static_cast<RunCrazyState*>(state)->pos);
}

void Goals::run_crazy_start(T& t, const Row& row, void* state) {
    const RunCrazyState& s = *static_cast<RunCrazyState*>(state);
    ai::nav_move_to(t.mind, t.self, t.env, s.pos[0], s.pos[1], s.pos[2], 1, row.speed);
}

bool Goals::run_crazy_can_continue(T& t, const Row&, void*) {
    Game& g = t.g;
    return !g.ents_.horse_flag(t.row, entity::horse::kTame) && !t.mind.nav.done() && g.is_vehicle(t.row);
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
        if (static_cast<i32>(t.next_int(static_cast<u32>(kMaxTemper))) < temper) return g.tame_horse(t.row, rider);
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

// getAmbientSound: `sound`, its class's - and of a foal another.
u32 Game::horse_voice(u32 row, u32 sound) const {
    if (ents_.type[row] == entity_type::kHorse && age_of(row) < 0) return snd::kEntityBabyHorseAmbient;
    return sound;
}

// AbstractHorse.isImmobile: "super.isImmobile() && isVehicle() && isSaddled() || isEating() || isStanding()" - one that grazes or
// stands wants nothing, and one that dies with nobody on it goes on wanting what it did, for its twenty ticks.
bool Game::horse_immobile(u32 row) const {
    if (ents_.horse_flag(row, entity::horse::kEating | entity::horse::kStanding)) return true;
    return UNLIKELY(dead_or_dying(row)) && is_vehicle(row) && saddled(row);
}

// standIfPossible, setStanding: "if (canPerformRearing() && (isEffectiveAi() || level().isClientSide())) setStanding(20)". (Whom
// a player steers is moved by their client, and is none: Entity.isLocalInstanceAuthoritative.)
void Game::stand_if_possible(u32 row) {
    if (!rears(ents_.type[row]) || no_ai(row) || driver_of(row) != kNone) return;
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
    c.temper = std::min(std::max(java_add(c.temper, amount), 0), kMaxTemper);
}

// tameWithName: whose it is, and hearts.
void Game::tame_horse(u32 row, u32 pi) {
    if (HorseOwn* h = own_of(mind_of(ents_.slot[row]))) h->owner = ents_.uuid[pi], h->has_owner = true;
    ents_.set_horse_flag(row, entity::horse::kTame, true);
    entity_event(row, kEventTamingSucceeded);
}

// AbstractHorse.aiStep, behind Animal's: it mends by a point on a draw in nine hundred, and begins to graze on one in
// three hundred where it stands on grass with nobody on it - for fifty ticks, in which it wants nothing (horse_immobile). Then
// what AbstractHorse.tick counts: its mouth shuts, it comes down again.
void Game::horse_step(u32 row, ai::Mind& m) {
    HorseOwn& h = own<HorseOwn>(m, mobs::kClassAbstractHorse);
    if (LIKELY(!dead_or_dying(row))) {
        if (UNLIKELY(random_int(900) == 0)) heal(row, 1.0f);
        if (!ents_.horse_flag(row, entity::horse::kEating) && !is_vehicle(row) && UNLIKELY(random_int(300) == 0)) {
            const world::BlockState below =
                world_.block(floor_int(ents_.x[row]), floor_int(ents_.y[row]) - 1, floor_int(ents_.z[row]));
            if (world::block_of(below) == world::block_of(gen::block::kGrassBlock))
                ents_.set_horse_flag(row, entity::horse::kEating, true);
        }
        if (ents_.horse_flag(row, entity::horse::kEating) && ++h.eating_counter > kGrazingTicks) {
            h.eating_counter = 0;
            ents_.set_horse_flag(row, entity::horse::kEating, false);
        }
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

// The step it takes with somebody on it, for what is heard of that (AbstractHorse.playStepSound: gallopSoundCounter); nought: it
// is heard to walk. "canGallop" is true of all but what may have a chest.
i32 Game::horse_gallops(u32 row) {
    if (LIKELY(!is_vehicle(row)) || entity::is_chested_horse(ents_.type[row]) || entity::is_camel(ents_.type[row])) return 0;
    HorseOwn* h = own_of(mind_of(ents_.slot[row]));
    if (!h) return 0;
    h->gallop_sounds = java_add(h->gallop_sounds, 1);
    return h->gallop_sounds;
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
void Game::horse_drops(u32 row) {
    const u32 slot = ents_.slot[row];
    const Hold* h = holds_.find(slot);
    if (!h) return;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    for (u32 i = 0; i < h->size; ++i) {
        const ItemStack stack = h->items[i];
        if (stack.empty() || stack.enchantment_level(gen::reg::enchantment::kVanishingCurse)) continue;
        spawn_item(stack, x, y, z, 10);  // spawnAtLocation: setDefaultPickUpDelay
        if (!(h = holds_.find(slot))) return;
    }
}

// ---------------------------------------------------------------------------- a hand

// AbstractHorse.handleEating: true: it took it. It falls in love if it may, mends, grows, and thinks better of who feeds it -
// which one that is tame does only of a food that was some other good to it - and is heard to eat, its mouth open.
bool Game::horse_eats(u32 row, u32 pi, u32 item) {
    const Meal* const meal = meal_of(item);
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
        if ((c ? c->temper : 0) < kMaxTemper) {
            modify_temper(row, meal->temper);
            used = true;
        }
    }
    if (!used) return false;
    // eating(): openMouth, and the sound where it is.
    if (HorseOwn* h = own_of(mind_of(ents_.slot[row]))) {
        h->mouth_counter = 1;
        ents_.set_horse_flag(row, entity::horse::kOpenMouth, true);
    }
    const u32 sound = voice_of(ents_.type[row], age_of(row) < 0).eats;
    if (const entity::Cold* c = ents_.cold(row); sound && !(c && (c->bits & entity::cold::kSilent)))
        mob_play_sound(row, sound, 1.0f, 1.0f + (random_float() - random_float()) * 0.2f);
    return true;
}

// mobInteract, of its class and of AbstractHorse. kPass: what is above them is asked - Animal's and AgeableMob's, of a young one
// and of one that somebody sits on; kFail: it answered "PASS", and nobody else is.
Game::Used Game::horse_interact(u32 pi, u32 row, u32 hand) {
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    if (mobs::kMobOf[type] == mobs::kNoMob) return Used::kPass;
    const Inventory& inv = players_[pi].menu.inv;
    const ItemStack held = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];  // (a copy: the hand changes)
    const bool baby = age_of(row) < 0, ridden = is_vehicle(row);
    const bool tame = ents_.horse_flag(row, entity::horse::kTame);
    const bool looks_in = tame && !baby && players_[pi].shift;  // shouldOpenInventory: isSecondaryUseActive
    const bool dandelion =
        baby && (inv.selected_item().item() == it::kGoldenDandelion || inv.items[inv::kOffhand].item() == it::kGoldenDandelion);
    if (!ridden && !looks_in && !dandelion && !held.empty()) {
        if (is_food(type, held)) {  // fedFood
            if (!horse_eats(row, pi, held.item())) return Used::kFail;
            consume(pi, hand);
            return Used::kSuccessServer;
        }
        if (!tame) {
            make_mad(row);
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
        const entity::Cold* c = ents_.cold(row);
        const bool armored = c && c->worn[equip::kBody].equip_slot() == equip::kBody && !c->worn[equip::kBody].empty();
        if (held.equip_slot() == equip::kBody && can_use_slot(row, equip::kBody) && pickup::fits(held, type) && !armored) {
            equip_in_world(row, equip::kBody, held.with_count(1));  // equipBodyArmor: "consumeAndReturn(1, player)"
            ents_.make_cold(ents_.by_slot(slot)).drop_chance[equip::kBody] = kGuaranteedDrop;
            consume(pi, hand);
            return Used::kSuccess;
        }
    }
    // doPlayerRide: it stops what it is at, the player looks where it does, and gets on.
    ents_.set_horse_flag(row, entity::horse::kEating, false);
    clear_standing(row);
    ents_.yaw[pi] = ents_.yaw[row], ents_.pitch[pi] = ents_.pitch[row];
    start_riding(pi, row);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- somebody on it

// AbstractHorse.tickRidden, getRiddenRotation: it is turned as who steers it looks, and half as far up or down.
void Game::horse_ridden(u32 row, u32 driver) { turn_ridden(row, ents_.yaw[driver], ents_.pitch[driver] * 0.5f); }

// AbstractHorse.addPassenger: "passenger.absSnapRotationTo(getViewYRot(0.0f), getViewXRot(0.0f))" - its head's, as that was a
// tick ago, which of one that stands to be got on is what it is.
void Game::horse_boarded(u32 row, u32 rider) {
    ents_.yaw[rider] = std::fmod(ents_.head_yaw[row], 360.0f);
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
    mob_play_sound(row, voice_of(ents_.type[row], age_of(row) < 0).jumps, 0.4f, 1.0f);
}

void Game::horse_jump_ends(u32) {}  // handleStopJump: nothing

// ---------------------------------------------------------------------------- its screen

// getInventoryColumns: of three places each, what its chest holds.
u32 Game::mount_columns(u32) const { return 0; }

// openCustomInventoryScreen, ServerPlayer.openHorseInventory: of a tame one that nobody sits on, or this player does. (A camel's
// asks neither.)
void Game::open_horse_inventory(u32 pi, u32 row) {
    const u32 type = ents_.type[row];
    if (!entity::is_horse(type)) return;
    if (!entity::is_camel(type) && ((is_vehicle(row) && vehicle_of(pi) != row) || !ents_.horse_flag(row, entity::horse::kTame)))
        return;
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
// says "owner.onEquipItem" before it, and setItemSlot says it again: what is put on is heard twice.
void Game::mount_gear_changed(u32 pi, u32 slot, bool put_on) {
    const Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kMount) return;
    const u32 row = ents_.resolve(p.open_entity);
    if (row == kNone) return;
    if (put_on) {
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

bool Game::dispense_chest(proto::BlockPos) { return false; }

// ---------------------------------------------------------------------------- its tag

// AbstractHorse.readAdditionalSaveData: "EatingHaystack", "Bred", "Temper", "Tame", "Owner"; Horse's: "Variant". (A camel's own
// are read with its pose: entity_tags.cpp.)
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
}

void Game::take_horse_tag(u32 slot, HorseTag&& tag) {
    if (HorseOwn* h = own_of(mind_of(slot))) h->owner = tag.owner, h->has_owner = tag.has_owner;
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
    if (type == entity_type::kHorse) number("Variant", c ? c->horse_variant : 0);
}

}  // namespace server
