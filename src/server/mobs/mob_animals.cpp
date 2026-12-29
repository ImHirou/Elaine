// SPDX-License-Identifier: GPL-3.0-or-later
// What an animal is beside its goals (docs/conventions/mob-ai.md, "A class's own code"): love and what
// comes of it, what a hand does to one, what one is made as where it spawns, what it sounds like, and
// what the farm animals do of their own - a sheep's wool, a chicken's eggs, a cow's milk, a mooshroom.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Animal (mobInteract, setInLove, canFallInLove, isInLove, resetLove, canMate, aiStep, customServerAiStep,
//   actuallyHurt, spawnChildFromBreeding, finalizeSpawnChildFromBreeding, usePlayerItem),
//   AgeableMob.mobInteract (the golden dandelion: canUseGoldenDandelion, setAgeLocked, setAgeLockedData),
//   PathfinderMob.isPanicking, Mob.convertTo with ConversionType.SINGLE,
//   Sheep (mobInteract, shear, readyForShearing, ate, getBreedOffspring, finalizeSpawn), SheepColorSpawnRules,
//   DyeColor.getMixedColor, Chicken (aiStep: the eggs; getBreedOffspring, finalizeSpawn),
//   AbstractCow.mobInteract (milk), Cow and Pig (getBreedOffspring, finalizeSpawn, getSoundSet),
//   MushroomCow (mobInteract, shear, getOffspringVariant), VariantUtils.selectVariantToSpawn,
//   LivingEntity.dropFromShearingLootTable / dropFromGiftLootTable
// (Frog.finalizeSpawn, spawnChildFromBreeding and playEatingSound are here too, each where the others' is.)
//
// What an animal keeps of its own - Animal.inLove, Chicken.eggTime - is behind its mind (goals.hpp: AnimalOwn,
// ChickenOwn), and a count that goes down a tick at a time is kept as the pass over the entities in which it
// is over: nothing is counted for an animal that only stands. (Vanilla counts where an entity ticks: in a chunk
// that is loaded and does not tick that pass goes along by one with each that goes by - passed_by -, as a baby's
// does.) What is shown of it - a variant, a sheep's wool - is the entity's (entity::Cold), and goes with it to
// whoever sees it.
//
// What is NOT here:
//   * what lightning makes of a mooshroom and of a pig: server/lightning.cpp.
#include <algorithm>
#include <cmath>
#include <utility>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/cubes.hpp"
#include "server/mobs/goals.hpp"
#include "server/records/teams.hpp"

#include "entity/variant_choice.hpp"
#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_level.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace gp = proto::gen::physics;
namespace it = proto::gen::item;

namespace {

constexpr i32 kParentAge = 6000;                  // Animal.PARENT_AGE_AFTER_BREEDING
constexpr i32 kLoveTime = 600;                    // Animal.setInLove
constexpr u8 kWoolColor = 15, kWoolSheared = 16;  // Sheep.DATA_WOOL_ID

// MushroomCow.getEffectsFromItemStack: what a stew of this does; null where it is no flower.
const mobs::StewFlower* stew_flower(const ItemStack& stack) {
    if (stack.empty()) return nullptr;
    for (const mobs::StewFlower& f : mobs::kStewFlowers)
        if (f.item == stack.item()) return &f;
    return nullptr;
}
bool is_brown(const entity::Cold* c) { return c && c->variant == entity::kMooshroomBrown + 1u; }

const mobs::Mob* mob_of(u32 type) {
    const u8 mi = mobs::kMobOf[type];
    return mi == mobs::kNoMob ? nullptr : &mobs::kMobs[mi];
}

}  // namespace

// ---------------------------------------------------------------------------- what it is one of

// Cow.setVariant ..., Sheep.setColor / setSheared: the synchronized value, told to whoever sees it where it is
// another than it was.
void Game::set_variant(u32 row, u32 id) {
    const entity::Variants v = entity::variants_of(ents_.type[row]);
    if (v.data == entity::kNoData) return;
    const entity::Cold* had = ents_.cold(row);
    if ((had && had->variant ? had->variant - 1u : v.standard) == id) return;
    ents_.make_cold(row).variant = static_cast<u8>(id + 1);
    ents_.dirty[row] |= 1u << v.data;
}

void Game::set_sound_variant(u32 row, u32 id) {
    const entity::Variants v = entity::variants_of(ents_.type[row]);
    if (v.sound_data == entity::kNoData) return;
    const entity::Cold* had = ents_.cold(row);
    if ((had && had->sound ? had->sound - 1u : v.sound_standard) == id) return;
    ents_.make_cold(row).sound = static_cast<u8>(id + 1);
    ents_.dirty[row] |= 1u << v.sound_data;
}

// VariantUtils.selectVariantToSpawn(SpawnContext.create(level, at), its registry), where a data pack has a say in which variants
// there are and where they come. kNothing: none comes there.
u32 Game::choose_variant(const entity::VariantChoice& of, BlockPos at) {
    const auto in_piece = [&](auto&& asked) {
        // StructureCheck: "structureManager().getStructureWithPieceAt(pos, requiredStructures).isValid()"
        const world::Chunk* const c = world_.find(at.x >> 4, at.z >> 4);
        if (!c) return false;
        const auto boxes = world::boxes_of(*c);
        return std::any_of(boxes.begin(), boxes.end(), [&](const world::StructureBox& b) {
            return !b.whole() && asked(b.structure()) &&
                   b.contains(static_cast<u32>(at.x) & 15, at.y, static_cast<u32>(at.z) & 15);
        });
    };
    return of.pick({biome_at(at.x, at.y, at.z), static_cast<double>(moon_brightness(at))}, in_piece,
                   [this](u32 bound) { return random_int(bound); });
}

void Game::set_wool(u32 row, u8 wool) {
    const entity::Cold* had = ents_.cold(row);
    if ((had ? had->wool : 0) == wool) return;
    ents_.make_cold(row).wool = wool;
    ents_.dirty[row] |= 1u << ed::sheep::kWool;
}

// What a table asks of an entity that only the entity knows (LootContext's THIS_ENTITY: whether it is young -
// LivingEntity.isBaby, a zombie's too -, what it sits on, a sheep's colour and whether it is shorn, a chicken's variant, a
// mooshroom's, how large a slime is, whether a raider is a captain; its ATTACKING_ENTITY: a frog's).
void Game::loot_who(u32 row, loot::Who& who) const {
    const entity::Cold* c = ents_.cold(row);
    who.baby = c && is_small(row, *c);
    who.sheep_color = c ? c->wool & kWoolColor : 0;
    who.sheared = c && (c->wool & kWoolSheared);
    if (const u32 on = vehicle_of(row); UNLIKELY(on != kNone)) who.vehicle = ents_.type[on];
    const entity::Variants v = entity::variants_of(ents_.type[row]);
    who.variant = v.data == entity::kNoData ? 0 : c && c->variant ? static_cast<u8>(c->variant - 1) : v.standard;
    if (UNLIKELY(raider_own(row) != nullptr))  // (hasRaid: its own has let go of it by now, but one that goes on about it counts)
        who.raider = static_cast<i8>((has_raid(row) ? 1 : 0) | (is_captain(row) ? 2 : 0));
    // (Of a frog a table asks by another count than its registry's ids: loot::Who.)
    if (UNLIKELY(ents_.type[row] == entity_type::kFrog))
        who.frog_variant = who.variant == reg::frog_variant::kTemperate ? 0
                           : who.variant == reg::frog_variant::kWarm    ? 1
                           : who.variant == reg::frog_variant::kCold
                               ? 2
                               : 3;  // (a data pack's, which no table of the jar's asks for)
    if (UNLIKELY(CubeCode::is_cube(ents_.type[row]))) who.slime_size = CubeCode::size(*this, row);
}

// AbstractCow.getSoundSet, Pig's, Chicken's: the sounds of the sound variant it has - of a young one where
// the variant has others for it. None: its class names its sounds itself.
const mobs::SoundSet* Game::sound_set(u32 row) const {
    static constexpr const base::Rows<mobs::SoundSet>* kTables[] = {&mobs::kCowSounds, &mobs::kPigSounds, &mobs::kChickenSounds,
                                                                    &mobs::kWolfSounds};
    static_assert(mobs::kSoundsCow == 2 && mobs::kSoundsPig == 3 && mobs::kSoundsChicken == 4 && mobs::kSoundsWolf == 5);
    const mobs::Mob* mob = mob_of(ents_.type[row]);
    if (!mob || mob->sounds == mobs::kSoundsNone) return nullptr;
    if (UNLIKELY(mob->sounds == mobs::kSoundsClassicCow)) return &mobs::jar::kCowSounds[mob->sound_default];
    const entity::Cold* c = ents_.cold(row);
    const u32 variant = c && c->sound ? c->sound - 1u : mob->sound_default;
    const u32 at = mob->young_sounds ? variant * 2 + (c && c->age < 0 ? 1 : 0) : variant;
    const base::Rows<mobs::SoundSet>& all = *kTables[mob->sounds - mobs::kSoundsCow];
    DCHECK(at < all.size());
    return &all[at];
}

// SheepColorSpawnRules.getSheepColor, by the level's random (a structure's sheep have theirs of the chunk's: worldgen/mobs.cpp).
u8 Game::random_sheep_color(u32 climate) {
    return entity::sheep_color(climate, [this](u32 bound) { return static_cast<i32>(random_int(bound)); });
}

// The finalizeSpawn of a farm animal's class, before Mob's: a sheep's colour by the biome it stands in; a
// cow's, a pig's, a chicken's variant by it (VariantUtils.selectVariantToSpawn: of the variants whose
// conditions hold, those of the highest priority - which is one, drawn all the same) and a sound variant
// drawn from all there are.
void Game::finalize_animal(u32 row, SpawnGroup& group) {
    const mobs::Mob* mob = mob_of(ents_.type[row]);
    if (!mob || !(mob->classes & mobs::kClassAgeableMob)) return;
    if (UNLIKELY(mob->classes & mobs::kClassStrider)) {  // Strider's: who sits on it (server/mobs/mob_strider.cpp)
        finalize_strider(row, group);
        if (row == kNone) return;
    }
    const u16 biome = biome_at(floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row]));
    const u32 climate = mobs::climate_of(biome);
    // Hoglin.finalizeSpawn, before AgeableMob's: "if (level.getRandom().nextFloat() < 0.2f) setBaby(true)"
    // (PROBABILITY_OF_SPAWNING_AS_BABY).
    if ((mob->classes & mobs::kClassHoglin) && random_float() < 0.2f) set_age(row, baby_start_age(ents_.type[row]));
    if (mob->classes & mobs::kClassSheep) set_wool(row, random_sheep_color(climate));  // (one just made: it has its wool)
    // (`else`: what the jar's own conditions come to, one variant a biome; where a data pack has a say it is asked instead.)
    const auto drawn = [&](entity::VariantsOf kind, u32 otherwise) {
        if (const entity::VariantChoice* const of = entity::variant_choice[kind]; UNLIKELY(of != nullptr)) {
            const u32 variant = choose_variant(*of, {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
            if (variant != entity::VariantChoice::kNothing) set_variant(row, variant);  // "ifPresent(this::setVariant)"
            return;
        }
        random_int(1);  // Util.getRandomSafe(selected, random)
        set_variant(row, otherwise);
    };
    if (mob->classes & mobs::kClassFrog) {  // Frog's: of biomes of its own - and what its brain begins with (initMemories)
        drawn(entity::kFrogVariants, mobs::frog_of(biome));
        frog_memories(row);  // (server/mobs/mob_frog.cpp)
    } else if (mob->variants != mobs::kVariantsNone) {
        const u32 type = ents_.type[row];
        drawn(type == entity_type::kPig       ? entity::kPigVariants
              : type == entity_type::kChicken ? entity::kChickenVariants
                                              : entity::kCowVariants,
              mobs::kVariantOf[climate]);
        // <Kind>SoundVariants.pickRandomSoundVariant: Registry.getRandom
        set_sound_variant(row, random_entry(type == entity_type::kPig       ? reg::pig_sound_variant::kRegistry
                                            : type == entity_type::kChicken ? reg::chicken_sound_variant::kRegistry
                                                                            : reg::cow_sound_variant::kRegistry));
    }
    if (mob->classes & mobs::kClassGoat) finalize_goat(row);  // (server/mobs/mob_goat.cpp)
    // AgeableMob.finalizeSpawn, behind its class's: of the animals that spawn together (AgeableMobGroupData),
    // each one after the first is a young one on a draw in twenty - of polar bears, every one after the first:
    // PolarBear.finalizeSpawn, "if (groupData == null) groupData = new AgeableMobGroupData(1.0f)" (the draw is made
    // all the same: "random.nextFloat() <= babySpawnChance"). Of a frog, which is never young, too: "setAge(getBabyStartAge())"
    // asks nobody whether it can be - it is as large as any, and is not to be bred until it is loaded again (set_age). Of a group
    // that has none ("isShouldSpawnBaby()": SpawnGroup::baby_chance is nought) nothing is drawn.
    if (group.kind == SpawnGroup::kNone) {
        group.kind = SpawnGroup::kAgeable;
        if (mob->classes & mobs::kClassPolarBear) group.baby_chance = 1.0f;
    }
    if (group.kind == SpawnGroup::kAgeable) {
        if (group.size > 0 && group.baby_chance > 0.0f && random_float() <= group.baby_chance)
            set_age(row, baby_start_age(ents_.type[row]));
        if (group.size < 255) ++group.size;
    }
}

// ---------------------------------------------------------------------------- love

// Animal.isInLove - "inLove > 0", of an animal whose age is nought (customServerAiStep and aiStep: "if (getAge()
// != 0) inLove = 0").
bool Game::in_love(u32 row) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !(m->bits & ai::kInLove)) return false;
    if (entity_tick_ < own<AnimalOwn>(*m, mobs::kClassAnimal).love_until && age_of(row) == 0) return true;
    reset_love(row);
    return false;
}

// Animal.getInLoveTime: the ticks of love it has left - or less than nought, which is none: a tag's `InLove` is any int, and
// a tick takes one off what is above nought alone.
i32 Game::love_time(u32 row) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassAnimal)) return 0;
    const AnimalOwn& own_ = own<AnimalOwn>(*m, mobs::kClassAnimal);
    if (!(m->bits & ai::kInLove)) return own_.love_below;
    const u64 next = next_pass();
    return own_.love_until > next ? static_cast<i32>(std::min<u64>(own_.love_until - next, 0x7FFFFFFF)) : 0;
}

// Animal.loveCause: whose hand it was that fed it, if anybody's. (Kept as vanilla keeps it: also when the love is over.)
bool Game::love_cause(u32 row, Uuid& cause) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassAnimal) || !own<AnimalOwn>(*m, mobs::kClassAnimal).has_cause) return false;
    cause = own<AnimalOwn>(*m, mobs::kClassAnimal).love_cause;
    return true;
}

// Animal.setInLoveTime, and what a tag says of who it was that fed it (loveCause). `aged`: the tag gives it an age as well, and
// what has one is in no love - once it has had a tick (own_step).
void Game::set_love_time(u32 row, i32 ticks, const Uuid* cause, bool aged) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassAnimal)) return;
    AnimalOwn& own_ = own<AnimalOwn>(*m, mobs::kClassAnimal);
    own_.love_until = ticks > 0 ? next_pass() + static_cast<u64>(ticks) : 0;
    own_.love_below = std::min(ticks, 0);
    m->bits = static_cast<u8>(ticks > 0 ? m->bits | ai::kInLove : m->bits & ~ai::kInLove);
    own_.love_ends = aged && ticks != 0;
    if (own_.love_ends) m->bits |= ai::kOwnStep;
    if (cause) own_.love_cause = *cause, own_.has_cause = true;
}

void Game::forget_love_cause(u32 row) {
    if (ai::Mind* m = mind_of(ents_.slot[row]); m && is_a(*m, mobs::kClassAnimal))
        own<AnimalOwn>(*m, mobs::kClassAnimal).has_cause = false;
}

// Animal.resetLove
void Game::reset_love(u32 row) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassAnimal)) return;
    AnimalOwn& own_ = own<AnimalOwn>(*m, mobs::kClassAnimal);
    own_.love_until = 0, own_.love_below = 0;
    m->bits &= static_cast<u8>(~ai::kInLove);
}

// Animal.setInLove(player): six hundred ticks of it, and its hearts to whoever sees it (entity event 18).
void Game::set_in_love(u32 row, u32 pi) {
    const Uuid cause = pi != kNone ? ents_.uuid[pi] : Uuid{};
    set_love_time(row, kLoveTime, pi != kNone ? &cause : nullptr);
    entity_event(row, 18);
}

// PathfinderMob.isPanicking: its brain remembers that it does, or a PanicGoal of it runs.
bool Game::panicking(u32 row) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    // "if (!brain.isBrainDead() && brain.hasMemoryValue(MemoryModuleType.IS_PANICKING)) return true"
    if (m && UNLIKELY(m->bits & ai::kHasBrain) && brain_panicking(*m)) return true;
    if (!m || !m->running[0]) return false;
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[m->type]];
    for (u32 left = m->running[0]; left; left &= left - 1)
        if (const u8 kind = mobs::kRows[mob.goals + static_cast<u32>(std::countr_zero(left))].kind;
            kind == mobs::kGoalPanic || kind == mobs::kGoalMountPanic || kind == mobs::kGoalTamableAnimalPanic ||
            kind == mobs::kGoalFoxPanic || kind == mobs::kGoalPandaPanic || kind == mobs::kGoalTurtlePanic ||
            kind == mobs::kGoalRabbitPanic)
            return true;
    return false;
}

// <Class>.getBreedOffspring(level, partner), of what it draws: what the young one of the two is one of.
Game::Offspring Game::offspring_of(u32 row, u32 partner) {
    const mobs::Mob& mob = *mob_of(ents_.type[row]);
    const entity::Cold* mine = ents_.cold(row);
    const entity::Cold* theirs = ents_.cold(partner);
    Offspring young;
    if (mob.variants != mobs::kVariantsNone) {
        // Cow, Pig, Chicken: "baby.setVariant(random.nextBoolean() ? getVariant() : partner.getVariant())"
        young.variant = random_int(2) != 0 ? (mine ? mine->variant : 0) : (theirs ? theirs->variant : 0);
    } else if (mob.classes & mobs::kClassMushroomCow) {
        // getOffspringVariant: of two alike, one time in 1024, the other colour; else that of one of them.
        const u8 a = mine && mine->variant ? static_cast<u8>(mine->variant - 1) : entity::kMooshroomRed;
        const u8 b = theirs && theirs->variant ? static_cast<u8>(theirs->variant - 1) : entity::kMooshroomRed;
        u8 baby;
        if (a == b && random_int(1024) == 0)
            baby = a == entity::kMooshroomBrown ? entity::kMooshroomRed : entity::kMooshroomBrown;
        else
            baby = random_int(2) != 0 ? a : b;
        young.variant = static_cast<u8>(baby + 1);
    } else if (mob.classes & mobs::kClassSheep) {
        // "sheep.setColor(DyeColor.getMixedColor(level, parent1DyeColor, parent2DyeColor))": what a recipe makes of
        // the two dyes, else one of the two.
        young.wool = mixed_dye(mine ? mine->wool & kWoolColor : 0, theirs ? theirs->wool & kWoolColor : 0);
    } else if (mob.classes & mobs::kClassGoat) {
        goat_offspring(row, partner, young);
    } else if (mob.classes & mobs::kClassAbstractHorse) {
        horse_offspring(row, partner, young);  // (server/mobs/mob_horse.cpp)
    }
    if (UNLIKELY(mob.classes & mobs::kClassTamableAnimal)) tame_offspring(row, young);  // (server/mobs/tame.cpp)
    if (const auto fn = hooks_of(ents_.type[row]).offspring; UNLIKELY(fn != nullptr) && !fn(*this, row, partner, young))
        young.type = mobs::kNoOffspring;
    return young;
}

// "offspring.setBaby(true); offspring.snapTo(x, y, z, 0.0f, 0.0f); level.addFreshEntityWithPassengers(offspring)":
// the young one, in the level. Its slot.
u32 Game::spawn_offspring(u32 type, double x, double y, double z, Offspring young) {
    const u32 slot = summon(type, x, y, z, 0.0f);
    const u32 baby = ents_.by_slot(slot);
    if (young.variant || young.wool || young.state) {
        entity::Cold& c = ents_.make_cold(baby);
        c.variant = young.variant, c.wool = young.wool, c.state = young.state;
    }
    // Hoglin.getBreedOffspring: "if (offspring != null) offspring.setPersistenceRequired()"
    if (type == entity_type::kHoglin) ents_.make_cold(baby).bits |= entity::cold::kPersistent;
    if (young.ram > 0) goat_cooldowns(baby, young.long_jump, young.ram);
    if (UNLIKELY(entity::is_horse(type))) horse_born(baby, young);  // (its coat, and what its parents gave it)
    set_age(baby, baby_start_age(type));
    if (UNLIKELY(young.tame)) {
        ents_.set_owner(baby, young.owner);
        set_tame(baby, true, true);
    }
    if (const auto fn = hooks_of(type).born; UNLIKELY(fn != nullptr)) fn(*this, baby, young);
    return slot;
}

// Animal.spawnChildFromBreeding(level, partner): the young one its class makes of the two (getBreedOffspring) -
// a baby where its parent stands - and finalizeSpawnChildFromBreeding: the two are not to be bred again for
// five minutes, their love is over, hearts, and between one and seven points of experience. Of two frogs that is all
// there is (Frog.spawnChildFromBreeding: "finalizeSpawnChildFromBreeding(level, partner, null)"): the one whose turn it is
// is pregnant now, and lays its spawn where it comes to water (behaviors_water.cpp).
void Game::breed(MobTick& t, u32 partner) {
    const mobs::Mob& mob = t.type;
    // "offspring == null": of none, or of one that may not be in peace (getBreedOffspring: EntityType.create's
    // canSpawn) - and then nothing of finalizeSpawnChildFromBreeding either. (Sniffer.spawnChildFromBreeding asks for
    // none: what it leaves is an egg - mob_sniffer.cpp. Nor does Frog's: one of the two is pregnant.)
    const bool lays = (mob.classes & mobs::kClassSniffer) != 0, frog = (mob.classes & mobs::kClassFrog) != 0;
    // (Of a horse and a donkey it is a mule: Horse.getBreedOffspring, Donkey's.)
    u32 type = UNLIKELY(entity::is_horse(t.mind.type)) ? horse_offspring_type(t.row, partner) : mob.offspring;
    if (!lays && !frog && (type == mobs::kNoOffspring || !can_spawn(type))) return;
    if (!frog && ents_.room() < 2) return;
    const double x = t.self.x, y = t.self.y, z = t.self.z;
    const Offspring young = frog ? Offspring{} : offspring_of(t.row, partner);
    if (UNLIKELY(young.type != ~0u)) {  // (its class's getBreedOffspring says which, or that there is none)
        if (young.type == mobs::kNoOffspring || !can_spawn(young.type)) return;
        type = young.type;
    }
    // finalizeSpawnChildFromBreeding: "cause.awardStat(Stats.ANIMALS_BRED); BRED_ANIMALS.trigger(cause, this, partner,
    // offspring)", before anything else of it. (The young one is told of once it is in the level, for only then is there one to
    // ask about - at the end; vanilla's is an object that comes into it behind all this.)
    const u32 by = who_bred(t.row, partner), partner_slot = ents_.slot[partner];
    if (by != kNone) award_stat(by, stat::gen::kAnimalsBred);
    both_bred(t, partner);
    entity_event(t.row, 18);
    if (mob_drops_) spawn_orb(x, y, z, static_cast<i32>(random_int(7)) + 1);
    u32 child = kNone;  // (its slot. "finalizeSpawnChildFromBreeding(level, partner, null)": a sniffer's, a frog's)
    if (lays)
        sniffer_lays(t.row);
    else if (!frog)
        child = spawn_offspring(type, x, y, z, young);
    t.row = ents_.by_slot(t.slot);
    if (by != kNone) Criteria::bred_animals(*this, by, t.row, ents_.by_slot(partner_slot), ents_.by_slot(child));
    if (frog)
        ai::set_unit(*t.brain, *t.def, mobs::kMemoryIsPregnant);  // "setMemory(MemoryModuleType.IS_PREGNANT, Unit.INSTANCE)"
}

// "Optional.ofNullable(getLoveCause()).or(() -> partner.getLoveCause())": whose hand brought the two together. (getLoveCause
// looks for a ServerPlayer in every dimension: EntityReference.getEntity, getPlayerInAnyDimension. So one who fed `row` and is in
// another by now has it in vanilla, and not whoever fed the partner - and here nobody has.)
u32 Game::who_bred(u32 row, u32 partner) {
    for (const u32 of : {row, partner}) {
        Uuid who;
        if (!love_cause(of, who)) continue;
        if (const u32 pi = entity_with(who); pi < players_.size()) return pi;
        if (others_.who(who)) return kNone;
    }
    return kNone;
}

// "setAge(6000); partner.setAge(6000); resetLove(); partner.resetLove()", of the two whose goal this is. (Of the six thousand
// ticks, this tick's is counted for whichever of the two has its aiStep still before it in this pass: the one whose goal this
// is, and the other if it ticks behind it.)
void Game::both_bred(MobTick& t, u32 partner) {
    const u32 partner_slot = ents_.slot[partner];
    set_age(t.row, kParentAge);
    --ents_.make_cold(t.row).grows_at;
    set_age(partner, kParentAge);
    if (movers_[partner_slot].order > movers_[t.slot].order) --ents_.make_cold(partner).grows_at;
    reset_love(t.row);
    reset_love(partner);
    wake(partner_slot);
}

// "gameEvent(GameEvent.SHEAR, player)", behind what shears took off a mob.
void Game::mob_sheared(u32 slot, u32 pi) {
    if (const u32 row = ents_.by_slot(slot); row != kNone) game_event_of(events::kShear, row, pi);
}

// Mob.ate, and of a sheep: its wool is back, and a young one is a minute older.
void Game::mob_ate(u32 row) {
    game_event_of(events::kEat, row);
    const mobs::Mob* mob = mob_of(ents_.type[row]);
    if (!mob || !(mob->classes & mobs::kClassSheep)) return;
    if (const entity::Cold* c = ents_.cold(row); c && (c->wool & kWoolSheared)) set_wool(row, c->wool & kWoolColor);
    if (can_age_up(row)) age_up(row, 60, false);
}

// ---------------------------------------------------------------------------- what its classes count

// Mob's constructor, of a type whose classes keep something (make_mind): a chicken's first egg is between five
// and ten minutes away ("eggTime = random.nextInt(6000) + 6000").
void Game::mob_made(ai::Mind& m) {
    if (is_a(m, mobs::kClassCreaking)) return creaking_made(m);    // (a Monster too, of which nothing is made: mob_creaking.cpp)
    if (is_a(m, mobs::kClassMonster)) return monster_made(m);      // (server/mobs/mob_monsters.cpp)
    if (is_a(m, mobs::kClassArmadillo)) return armadillo_made(m);  // (server/mobs/mob_armadillo.cpp)
    if (is_a(m, mobs::kClassCamel)) return camel_made(m);          // (server/mobs/mob_camel.cpp)
    if (is_a(m, mobs::kClassSniffer)) return sniffer_made(m);      // (server/mobs/mob_sniffer.cpp)
    if (is_a(m, mobs::kClassGoat)) return goat_made(m);            // (server/mobs/mob_goat.cpp)
    if (is_a(m, mobs::kClassLlama)) return llama_made(m);          // (server/mobs/mob_llama.cpp)
    if (!is_a(m, mobs::kClassChicken)) return;
    ChickenOwn& c = own<ChickenOwn>(m, mobs::kClassChicken);
    c.egg_at = kNever;
    set_egg_time(ents_.by_slot(m.slot), static_cast<i32>(random_int(6000)) + 6000);
}

// Chicken.eggTime: the ticks until it lays, counted while it is grown ("isAlive() && !isBaby() &&
// !isChickenJockey() && --eggTime <= 0").
void Game::set_egg_time(u32 row, i32 ticks) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassChicken)) return;
    ChickenOwn& c = own<ChickenOwn>(*m, mobs::kClassChicken);
    const entity::Cold* cold = ents_.cold(row);
    c.egg_time = ticks;
    c.egg_at = kNever;
    if (cold && cold->age < 0) return;  // (a young one: counted from the tick it is grown - age_changed)
    if (UNLIKELY(c.jockey)) return;
    // (The least int, which a tag may say, is the largest once one is taken off it: that is no egg, but one in 2^31 ticks.)
    const u64 left = ticks == INT32_MIN ? u64{1} << 31 : static_cast<u64>(std::max(ticks, 1));
    c.egg_at = next_pass() + left - 1;
    // (One that is looked at by then is entered anew when it is: as who grows up, set_age.)
    if (c.entered > entity_tick_ && c.entered <= c.egg_at) return;
    c.entered = c.egg_at;
    laying_.push_back({c.egg_at, ents_.handle(row)});
    std::push_heap(laying_.begin(), laying_.end(), [](const Due& a, const Due& b) { return a.at > b.at; });
}

i32 Game::egg_time(u32 row) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassChicken)) return 0;
    const ChickenOwn& c = own<ChickenOwn>(*m, mobs::kClassChicken);
    // (What a tag says that is less than one is as due, with its next tick, and until then as it was said - but for the least
    // int: of that there are 2^31 left, which as an int is the least, and one less with each tick.)
    if (c.egg_at == kNever || (c.egg_time <= 0 && c.egg_time != INT32_MIN)) return c.egg_time;
    const u64 next = next_pass();
    return c.egg_at >= next ? static_cast<i32>(static_cast<u32>(std::min<u64>(c.egg_at + 1 - next, u64{1} << 31))) : 0;
}

// AgeableMob.setAge across nought (ageBoundaryReached and what else follows from it): a chicken that is grown
// counts towards its egg from here, one that is young again does not; a goat hits as hard as its age has it.
void Game::age_changed(u32 row, bool was_baby) {
    if (const auto fn = hooks_of(ents_.type[row]).aged; UNLIKELY(fn != nullptr)) {
        const entity::Handle self = ents_.handle(row);
        fn(*this, row, was_baby);
        if ((row = ents_.resolve(self)) == kNone) return;
    }
    if (ents_.type[row] == entity_type::kHoglin) return hoglin_age_changed(row, !was_baby);  // (server/mobs/mob_hoglins.cpp)
    ai::Mind* m = mind_of(ents_.slot[row]);
    if (m && is_a(*m, mobs::kClassGoat)) return goat_aged(row, !was_baby);
    // AgeableMob's own, which the two above do not ask: one that has grown too wide for the boat it sits in gets out of it
    // ("!boat.hasEnoughSpaceFor(this)").
    if (was_baby && is_passenger(row))
        if (const u32 boat = vehicle_of(row); entity::is_boat(ents_.type[boat]) && !(size_of(row).width < size_of(boat).width))
            stop_riding(row);
    if (!m || !is_a(*m, mobs::kClassChicken)) return;
    ChickenOwn& c = own<ChickenOwn>(*m, mobs::kClassChicken);
    if (was_baby) {
        set_egg_time(row, c.egg_time);
    } else {
        c.egg_time = egg_time(row);
        c.egg_at = kNever;
    }
}

// The chickens whose time has come, as a pass over the entities begins (Chicken.aiStep): what the table of a
// laying chicken gives (BuiltInLootTables.CHICKEN_LAY: an egg of its variant's colour) where it stands, heard,
// and the next one five to ten minutes away.
void Game::lay_eggs_due() {
    const auto later = [](const Due& a, const Due& b) { return a.at > b.at; };
    while (!laying_.empty() && laying_.front().at <= entity_tick_) {
        const Due due = laying_.front();
        std::pop_heap(laying_.begin(), laying_.end(), later);
        laying_.pop_back();
        u32 row = ents_.resolve(due.who);
        if (row == kNone) continue;
        ai::Mind* m = mind_of(ents_.slot[row]);
        if (!m || !is_a(*m, mobs::kClassChicken)) continue;
        ChickenOwn& c = own<ChickenOwn>(*m, mobs::kClassChicken);
        if (c.egg_at == kNever || c.entered != due.at) continue;  // (young again, or counted anew since)
        if (dead_or_dying(row)) continue;                         // "isAlive()"
        // It has waited where its chunk did not tick, or waits there now (passed_by): not yet.
        if (c.egg_at > entity_tick_ || !ticks_where_it_is(row)) {
            c.entered = std::max(c.egg_at, entity_tick_ + 1);
            laying_.push_back({c.entered, due.who});
            std::push_heap(laying_.begin(), laying_.end(), later);
            continue;
        }
        const u32 slot = ents_.slot[row];
        const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
        std::vector<ItemStack> laid = mob_loot(row, gen::loot::kChickenLay);
        const bool any = !laid.empty();
        // "this::spawnAtLocation": an item where it stands, that can be picked up in ten ticks.
        for (ItemStack& stack : laid) spawn_at_location(std::move(stack), x, y, z);
        if ((row = ents_.by_slot(slot)) == kNone) continue;
        // "playSound(SoundEvents.CHICKEN_EGG, 1.0f, (random.nextFloat() - random.nextFloat()) * 0.2f + 1.0f)"
        if (any) {
            const float pitch = (random_float() - random_float()) * 0.2f + 1.0f;
            const entity::Cold* cold = ents_.cold(row);
            if (!(cold && (cold->bits & entity::cold::kSilent)))
                play_sound(gen::sound::kEntityChickenEgg, gp::kEntity[ents_.type[row]].sound_source, x, y, z, 1.0f, pitch);
            game_event_of(events::kEntityPlace, row);
        }
        set_egg_time(row, static_cast<i32>(random_int(6000)) + 6000);
    }
}

// ---------------------------------------------------------------------------- where a chunk does not tick

// "chunkSource.chunkMap.getDistanceManager().inEntityTickingRange(entity.chunkPosition().pack())", as the pass over the
// entities asks it (tick_entities) - for what is counted apart from its turn in that pass. (Nor has anything a tick here that
// a portal is about to put elsewhere in this dimension.)
bool Game::ticks_where_it_is(u32 row) const {
    const world::Chunk* chunk = world_.find(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]));
    return chunk != nullptr && chunk->entity_ticking() && !waits_for_exit(row);
}

// What is passed by where its chunk does not tick: ServerLevel.tick leaves it before commonTick, and nothing of it counts -
// not its ticks, nor what its classes' aiStep counts down (AgeableMob.age, Animal.inLove, Chicken.eggTime). What is kept as
// the pass it comes to something in is a pass further off for it. (Whatever is a count goes down in a tick, and waits by
// itself; a time of the world's - an anger's end, a camel's pose - goes on, as in vanilla.)
void Game::passed_by(u32 slot, u32 row) {
    ++movers_[slot].born;
    cold_waits(row);
    ai::Mind* m = mind_of(slot);
    if (!m) return;
    // (Not of a love that is over and that nobody has asked about since: it would have a tick again.)
    if (m->bits & ai::kInLove)
        if (AnimalOwn& a = own<AnimalOwn>(*m, mobs::kClassAnimal); a.love_until > entity_tick_) ++a.love_until;
    if (is_a(*m, mobs::kClassChicken))
        if (ChickenOwn& c = own<ChickenOwn>(*m, mobs::kClassChicken); c.egg_at != kNever) ++c.egg_at;
}

// ...of what is kept with the entity and not with a mind: its age.
void Game::cold_waits(u32 row) {
    const entity::Cold* had = ents_.cold(row);
    if (LIKELY(!had || had->grows_at == entity::kNotGrowing)) return;
    ++ents_.make_cold(row).grows_at;
}

// AgeableMob.aiStep, of what it counts tick by tick for forty ticks at a time (the mind's kOwnStep says there is
// something): a baby that was fed sparkles every fourth tick, and one a golden dandelion was used on shows
// every other tick whether it is kept from growing now (makeAgeLockedParticle). And Animal's, of the first tick of one that a
// tag gave a love and an age: "if (getAge() != 0) inLove = 0", which customServerAiStep asks before the age has moved on - of who
// has an AI -, and aiStep once it has.
void Game::own_step(u32 row, ai::Mind& m) {
    if (is_a(m, mobs::kClassAnimal) && std::exchange(own<AnimalOwn>(m, mobs::kClassAnimal).love_ends, false)) {
        const entity::Cold* c = ents_.cold(row);
        if (age_of(row) != 0 || !(c && (c->bits & entity::cold::kNoAi))) reset_love(row);
    }
    AgeableOwn& a = own<AgeableOwn>(m, mobs::kClassAgeableMob);
    const PoseSize size = size_of(row);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const auto random_x = [&](double mid) {
        return mid + static_cast<double>(size.width) * ((2.0 * random_double() - 1.0) * 1.0);
    };
    if (a.forced_age_timer > 0) {
        if (a.forced_age_timer % 4 == 0) {
            // "sendParticles(HAPPY_VILLAGER, getRandomX(1.0), getRandomY() + 0.5, getRandomZ(1.0), 1, 0.0, 0.0, 0.0, 0.0)"
            const double px = random_x(x), py = y + static_cast<double>(size.height) * random_double() + 0.5, pz = random_x(z);
            send_particles(gen::particle::kHappyVillager, px, py, pz, 1, 0.0, 0.0, 0.0, 0.0);
        }
        --a.forced_age_timer;
    }
    if (a.age_lock_timer > 0) {
        show_age_lock(row, a.age_lock_timer);
        --a.age_lock_timer;
    }
    if (a.forced_age_timer == 0 && a.age_lock_timer == 0) m.bits &= static_cast<u8>(~ai::kOwnStep);
}

// AgeableMob.makeAgeLockedParticle, of what its timer says (`left`, over nought: whose it is counts it): every other tick it is
// seen whether it is kept from growing now. (A tadpole's too, which is no AgeableMob.)
void Game::show_age_lock(u32 row, i32 left) {
    if (left % 2 != 0) return;
    const PoseSize size = size_of(row);
    const auto random_x = [&](double mid) {
        return mid + static_cast<double>(size.width) * ((2.0 * random_double() - 1.0) * 1.0);
    };
    const entity::Cold* c = ents_.cold(row);
    const bool locked = c && (c->bits & entity::cold::kAgeLocked);
    // "new Vec3(getRandomX(1.0), getRandomY(0.2) + getBbHeight() + yParticleOffset, getRandomZ(1.0))"
    const double px = random_x(ents_.x[row]);
    const double py = ents_.y[row] + static_cast<double>(size.height) * ((2.0 * random_double() - 1.0) * 0.2) +
                      static_cast<double>(size.height) + static_cast<double>(locked ? 0.2f : 0.0f);
    const double pz = random_x(ents_.z[row]);
    send_particles(locked ? gen::particle::kPauseMobGrowth : gen::particle::kResetMobGrowth, px, py, pz, 1, 0.0, 0.0, 0.0, 0.0);
}

// ---------------------------------------------------------------------------- a table of its own

// LivingEntity.dropFromLootTable(level, key, params, consumer), of a table the game names for what a mob gives
// while it lives (LootContextParamSets.SHEARING: the entity, the place, the tool; GIFT: the entity, the place; ENTITY_INTERACT:
// the entity as the one that is dealt with, `by` who deals with it, the tool): the stacks, none of them empty.
std::vector<ItemStack> Game::mob_loot(u32 row, u32 table, const ItemStack* tool, u32 by) {
    std::vector<ItemStack> out;
    if (const LootTable* const other = Tables::in_place_of_row(*this, table); UNLIKELY(other != nullptr)) {
        loot::Params given;
        const bool interact = table == gen::loot::kArmadilloBrush;  // dropFromEntityInteractLootTable: no THIS_ENTITY, no ORIGIN
        (interact ? given.target : given.self) = row;
        if (interact)
            given.interacting = by;
        else
            given.at(ents_.x[row], ents_.y[row], ents_.z[row]);
        given.tool = tool;
        Tables::roll(*this, *other, LootDraws::kSequence, given, 0, out);
        return out;
    }
    static const ItemStack kNoTool;
    struct Asked {
        Game* game;
    } asked{this};
    loot::Context ctx{world::kAir,
                      tool ? tool : &kNoTool,
                      true,
                      &asked,
                      [](void*, i32) { return world::kAir; },
                      [](void* user) { return static_cast<Asked*>(user)->game->random_float(); },
                      [](void* user, u32 bound) { return static_cast<Asked*>(user)->game->random_int(bound); }};
    loot::Who who;
    who.type = ents_.type[row];
    who.living = true;
    loot_who(row, who);
    ctx.who[0] = &who;
    loot::Drop drops[loot::kMaxDrops];
    for (u32 i = 0, n = loot::table_loot(ctx, table, drops); i < n; ++i) loot::split(drops[i], out);
    return out;
}

// ---------------------------------------------------------------------------- one mob becomes another

// Mob.convertTo(type, ConversionParams.single(this, keep, keep), ...): a new mob of `type` where this one is,
// turned and moving as it does, with what ConversionType.SINGLE.convert and convertCommon carry over - how far it
// fell, how it was last hurt, its absorption and its effects, how old it is (a zombie that is a baby is one still), who sits
// on it and what it sits on (hand_over_seats),
// its name, what its tag said of it, a zombie's doors; with `keep` what it holds and wears and the chance it drops each
// (keepEquipment) and whether it picks things up (preserveCanPickUpLoot: with `keep_pick_up` too - a hoglin's conversion
// keeps the one and not the other) - and this one is gone.
// kNone: none could be made, and this one stays.
u32 Game::convert_mob(u32 row, u32 type, bool keep, bool keep_pick_up) {
    namespace cold = entity::cold;
    if (!can_spawn(type) || ents_.full()) return kNone;  // Mob.convertTo: "entityType.create(level(), spawnReason)" - null
    const u32 old_slot = ents_.slot[row];
    const double fall = old_slot < movers_.size() ? movers_[old_slot].body.fall_distance : 0.0;
    const bool on_ground = (ents_.flags[row] & entity::flag::kOnGround) != 0;
    const bool no_gravity = (ents_.flags[row] & entity::flag::kNoGravity) != 0;
    const float body_yaw = mind_of(old_slot) ? mind_of(old_slot)->body_yaw : ents_.yaw[row];
    const u32 slot = summon(type, ents_.x[row], ents_.y[row], ents_.z[row], ents_.yaw[row]);
    row = ents_.by_slot(old_slot);
    u32 made = ents_.by_slot(slot);
    const std::string team = Teams::of(*this, row);  // (ConversionParams.single: "mob.getTeam()")
    // "to.copyPosition(from)": where it is, its yaw and its pitch. Where its head looks nobody sets: it is as LivingEntity's
    // constructor has it, "random.nextFloat() * 360.0f", and is shown so.
    ents_.pitch[made] = ents_.pitch[row], ents_.head_yaw[made] = random_float() * 360.0f;
    ents_.vx[made] = ents_.vx[row], ents_.vy[made] = ents_.vy[row], ents_.vz[made] = ents_.vz[row];
    if (slot < movers_.size() && movers_[slot].kind != gp::kMoverNone) {
        movers_[slot].body.fall_distance = fall;
        movers_[slot].body.on_ground = on_ground;
        movers_[slot].body.no_gravity = no_gravity;
        // "to.lastHurtByPlayerMemoryTime = from.lastHurtByPlayerMemoryTime; to.hurtTime = from.hurtTime"
        movers_[slot].vitals.hurt_time = movers_[old_slot].vitals.hurt_time;
        movers_[slot].vitals.by_player_time = movers_[old_slot].vitals.by_player_time;
    }
    if (on_ground) ents_.flags[made] |= entity::flag::kOnGround;
    if (no_gravity) ents_.set_no_gravity(made, true);
    if (ai::Mind* m = mind_of(slot)) m->body_yaw = body_yaw;
    if (UNLIKELY(ents_.mounted(row))) {
        hand_over_seats(old_slot, slot);
        if ((row = ents_.by_slot(old_slot)) == kNone || (made = ents_.by_slot(slot)) == kNone) return kNone;
    }
    // keepEquipment: "to.setItemSlot(slot, itemStack.copyAndClear()); to.setDropChance(slot,
    // from.getDropChances().byEquipment(slot))" in EquipmentSlot's order, of a slot that holds something - what it
    // holds is a weapon for a skeleton to choose its goal by (onEquipItem).
    if (keep && ents_.cold(row) != nullptr) {
        for (u32 s = 0; s < item::equip::kCount; ++s) {
            const entity::Cold& from = *ents_.cold(ents_.by_slot(old_slot));
            const ItemStack held = from.worn[s];
            const float chance = from.drop_chance[s];
            if (held.empty()) continue;
            set_mob_item(ents_.by_slot(slot), s, held);
            ents_.make_cold(ents_.by_slot(slot)).drop_chance[s] = chance;
        }
        row = ents_.by_slot(old_slot), made = ents_.by_slot(slot);
    }
    // "if (from.getLeashHolder() != null) to.setLeashedTo(from.getLeashHolder(), true)": before anybody is shown it. (The knot
    // the old one is tied to hears nothing of its going.)
    if (UNLIKELY(leashed(row))) {
        const entity::Lead held = *ents_.leads.find(old_slot);
        entity::Lead& lead = ents_.leads.make(slot);
        lead = held;
        lead.angular_momentum = 0;
    }
    // "from.getSleepingPos().ifPresent(to::setSleepingPos)" - and not its pose: a witch made of who slept stands, and is asleep.
    if (UNLIKELY(ents_.sleeping(row))) ents_.set_sleeping_pos(made, true, ents_.sleeping_pos(row));
    convert_common(old_slot, slot, keep && keep_pick_up);
    Teams::hand_on(*this, old_slot, slot, team);
    tracker_.created_as_it_is(ents_.by_slot(slot));  // "serverLevel.addFreshEntity(newMob)", behind all of that
    remove_entity(old_slot);                         // "if (params.type().shouldDiscardAfterConversion()) discard()"
    return slot;
}

// ConversionType.convertCommon(from, to, params): what a mob that another became, or that came of it (a slime of a larger one:
// mob_cubes.cpp), has of it whichever way it did. Both are in the world, and the new one is shown to nobody yet.
void Game::convert_common(u32 old_slot, u32 slot, bool keep_pick_up) {
    namespace cold = entity::cold;
    u32 row = ents_.by_slot(old_slot), made = ents_.by_slot(slot);
    const u32 type = ents_.type[made];
    // "to.addEffect(new MobEffectInstance(effect))" of each it has - none of what lies under one.
    if (ents_.effects.any(old_slot)) {
        std::vector<entity::Effect> had;
        for (const entity::Active& a : ents_.effects.list(old_slot)) had.push_back(a.now);
        for (const entity::Effect& e : had) add_effect(ents_.by_slot(slot), e, kNone);
        row = ents_.by_slot(old_slot), made = ents_.by_slot(slot);
    }
    if (const entity::Cold* from = ents_.cold(row)) {
        const i32 age = age_of(row);
        const bool doors = (from->monster & cold::kBreaksDoors) != 0;
        const bool baby = is_small(row, *from);
        entity::Cold& to = ents_.make_cold(made);
        from = ents_.cold(row);  // (a cold record that is made may move the others)
        to.name = from->name, to.data = from->data, to.tags = from->tags;
        // ("to.setAbsorptionAmount(from.getAbsorptionAmount())" comes before the effects and is clamped to what the
        // new mob may hold, which is nothing yet: what it has is what its absorption effect gave it above, in full.)
        to.forced_age = from->forced_age, to.portal_cooldown = from->portal_cooldown;
        to.safe_until = safe_for(row);  // "to.setInvulnerableTime(from.getInvulnerableTime())": counted from its first tick
        if (to.portal_cooldown > 0) watch_portal(made);
        to.bits |= from->bits & (cold::kNameVisible | cold::kSilent | cold::kInvulnerable | cold::kNoAi | cold::kPersistent |
                                 cold::kLeftHanded | (keep_pick_up ? cold::kPickUpLoot : 0));
        if (!to.name.empty()) ents_.dirty[made] |= 1u << ed::entity::kCustomName;
        // "if (from.isBaby()) to.setBaby(true)": of an AgeableMob an age - and between two of them "setAge(oldAgeable.getAge())"
        // -, of a zombie its flag; and "if (from instanceof Zombie && fromZombie.canBreakDoors() &&
        // to instanceof Zombie) toZombie.setCanBreakDoors(true)".
        if (entity_type::kInfo[type].ageable) {
            const bool aged = entity_type::kInfo[ents_.type[row]].ageable;
            if (const i32 its_age = aged ? age : baby ? baby_start_age(type) : 0; its_age != 0) set_age(made, its_age);
        }
        const u8 mob = mobs::kMobOf[type];
        if (mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassZombie)) {
            if (baby) set_baby_zombie(made, true);
            if (doors) set_can_break_doors(ents_.by_slot(slot), true);
        }
        // (...and of a young hoglin, which is one by its age: a zoglin that is a baby for good.)
        if (mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassZoglin) && baby) set_baby_zoglin(made, true);
    }
    // "if (from instanceof Bucketable fromBucketable && to instanceof Bucketable toBucketable) toBucketable.setFromBucket(
    // fromBucketable.fromBucket())"
    if (const entity::Cold* from = ents_.cold(ents_.by_slot(old_slot)); UNLIKELY(from && from->from_bucket))
        set_from_bucket(ents_.by_slot(slot));
    // "to.setSharedFlagOnFire(from.isOnFire())": it is seen to burn until its first tick, which puts out a fire that is none.
    row = ents_.by_slot(old_slot), made = ents_.by_slot(slot);
    if (UNLIKELY(on_fire(row))) ents_.set_shared_flag(made, entity::shared_flag::kOnFire, true);
    // "to.setNoGravity(from.isNoGravity())"
    if (UNLIKELY((ents_.flags[row] & entity::flag::kNoGravity) != 0) && (ents_.flags[made] & entity::flag::kNoGravity) == 0)
        take_gravity(slot);
}

// ---------------------------------------------------------------------------- a hand on an animal

// AgeableMob.canAgeUp: "isBaby() && !isAgeLocked()" - and isBaby: "canBeABaby() && getAge() < 0". (Not of a dead horse:
// grows_up.)
bool Game::can_age_up(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    return c && c->age < 0 && !(c->bits & entity::cold::kAgeLocked) && grows_up(ents_.type[row]);
}

// (`source`: whose sound it is - a hand's shears are the PLAYERS', a dispenser's the BLOCKS'.)
// Sheep.shear: it is heard, what the table of a shorn sheep gives - one to three of its wool - lies about it,
// each thrown a little its own way, and it is shorn.
void Game::shear_sheep(u32 row, const ItemStack& tool, u32 source) {
    const u32 slot = ents_.slot[row];
    entity_sound(slot, gen::sound::kEntitySheepShear, source, 1.0f, 1.0f);
    const std::vector<ItemStack> wool = mob_loot(row, gen::loot::kShearSheep, &tool);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    for (const ItemStack& stack : wool) {
        if (UNLIKELY(item::broken(stack))) continue;  // (spawnAtLocation: null, and "if (entity != null)" - nothing is drawn)
        for (u32 k = 0; k < stack.count(); ++k) {
            // "spawnAtLocation(level, drop.copyWithCount(1), 1.0f)" - an ItemEntity as its constructor throws it -
            // and "getDeltaMovement().add((nextFloat() - nextFloat()) * 0.1f, nextFloat() * 0.05f, (nextFloat() -
            // nextFloat()) * 0.1f)".
            double vx = random_double() * 0.2 - 0.1, vy = 0.2, vz = random_double() * 0.2 - 0.1;
            vx = vx + static_cast<double>((random_float() - random_float()) * 0.1f);
            vy = vy + static_cast<double>(random_float() * 0.05f);
            vz = vz + static_cast<double>((random_float() - random_float()) * 0.1f);
            spawn_item(stack.with_count(1), x, y + 1.0, z, vx, vy, vz, 10);
        }
    }
    if ((row = ents_.by_slot(slot)) == kNone) return;
    const entity::Cold* c = ents_.cold(row);
    set_wool(row, static_cast<u8>((c ? c->wool : 0) | kWoolSheared));
}

// MushroomCow.shear: it is heard, and is a cow from here on (Mob.convertTo) - with a puff where it stood and
// five of its mushrooms at its head.
void Game::shear_mooshroom(u32 row, const ItemStack& tool, u32 source) {
    const u32 slot = ents_.slot[row];
    // (Told now, to whoever sees it: when the tick's sounds go out there is no mooshroom any more.)
    entity_sound_now(row, gen::sound::kEntityMooshroomShear, source, 1.0f, 1.0f);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const PoseSize size = size_of(row);
    const std::vector<ItemStack> mushrooms =
        mob_loot(row, gen::loot::kShearMooshroom, &tool);  // (asked of the mooshroom: its colour)
    if ((row = ents_.by_slot(slot)) == kNone || convert_mob(row, entity_type::kCow) == kNone) return;
    // "level.sendParticles(ParticleTypes.EXPLOSION, getX(), getY(0.5), getZ(), 1, 0.0, 0.0, 0.0, 0.0)"
    send_particles(gen::particle::kExplosion, x, y + static_cast<double>(size.height) * 0.5, z, 1, 0.0, 0.0, 0.0, 0.0);
    for (const ItemStack& stack : mushrooms) {
        // "new ItemEntity(level(), getX(), getY(1.0), getZ(), drop.copyWithCount(1))" - and no delay but an item's own.
        for (u32 k = 0; k < stack.count(); ++k) spawn_item(stack.with_count(1), x, y + static_cast<double>(size.height), z, 0);
    }
}

// Mob.mobInteract, down the classes of the mob (each "return super.mobInteract(player, hand)" is the next
// paragraph): what the stack in the hand does to it.
Game::Used Game::mob_interact(u32 pi, u32 row, u32 hand) {
    // What is ridden: a rider gets on, a saddle on it - a horse's own (mob_horse.cpp), and a pig's, a strider's, a camel's
    // (mounts.cpp); where that passes, the rest is asked.
    if (const u32 type = ents_.type[row];
        UNLIKELY(entity::is_horse(type) || type == entity_type::kPig || type == entity_type::kStrider)) {
        const u32 its_slot = ents_.slot[row];
        const Used used =
            entity::is_horse(type) && !entity::is_camel(type) ? horse_interact(pi, row, hand) : mount_interact(pi, row, hand);
        if (used != Used::kPass) return used;
        if ((row = ents_.by_slot(its_slot)) == kNone) return Used::kPass;
    }
    if (!mob_of(ents_.type[row])) return Used::kPass;
    if (const auto fn = hooks_of(ents_.type[row]).interact; UNLIKELY(fn != nullptr)) {
        const u32 slot = ents_.slot[row];
        if (Used used = Used::kPass; fn(*this, pi, row, hand, used)) return used;
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
    }
    return mob_interact_shared(pi, row, hand);
}

// ...and what is not behind a hook of its class (class_hooks.hpp): "super.mobInteract(player, hand)" of one that has it.
Game::Used Game::mob_interact_shared(u32 pi, u32 row, u32 hand) {
    const mobs::Mob& mob = *mob_of(ents_.type[row]);
    Player& p = players_[pi];
    const ItemStack held =
        hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];  // (a copy: the hand changes)
    const u32 item = held.empty() ? 0 : held.item();
    const u32 slot = ents_.slot[row];
    const i32 age = age_of(row);
    const bool baby = age < 0 && can_be_baby(ents_.type[row]);  // (isBaby: a frog is none at any age)
    const ClassHooks& own_code = hooks_of(ents_.type[row]);

    // ---- Creeper.mobInteract: what lights one (#creeper_igniters) lights its fuse for good - heard by the others,
    // and worn by it, or used up.
    if ((mob.classes & mobs::kClassCreeper) && !held.empty()) {
        if (base::among(mobs::kCreeperIgniters, item)) {
            play_sound(item == it::kFireCharge ? gen::sound::kItemFirechargeUse : gen::sound::kItemFlintandsteelUse,
                       gp::kEntity[ents_.type[row]].sound_source, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f,
                       random_float() * 0.4f + 0.8f, pi);
            ents_.set_monster(row, entity::cold::kIgnited, true, ed::creeper::kIsIgnited);  // ignite()
            wake(slot);
            if (held.damageable())
                hurt_and_break(pi, hand, 1);
            else
                consume(pi, hand);
            return Used::kSuccess;
        }
    }
    // ---- Bogged.mobInteract: shears take its mushrooms - once ("readyForShearing: !isSheared()"; else Mob's: nothing)
    if ((mob.classes & mobs::kClassBogged) && item == it::kShears && !ents_.monster(row, entity::cold::kSheared)) {
        shear_bogged(row, held);
        mob_sheared(slot, pi);
        hurt_and_break(pi, hand, 1);
        return Used::kSuccess;
    }
    // ---- SnowGolem.mobInteract: shears take its pumpkin - while it has one ("readyForShearing: hasPumpkin()"; else
    // nothing: it asks no class above it)
    if (mob.classes & mobs::kClassSnowGolem) {
        if (item != it::kShears || ents_.monster(row, entity::cold::kSheared)) return Used::kPass;
        shear_snow_golem(row, held);
        mob_sheared(slot, pi);
        hurt_and_break(pi, hand, 1);
        return Used::kSuccess;
    }
    // ---- IronGolem.mobInteract: an iron ingot mends it (mob_iron_golem.cpp; else nothing: it asks no class above it)
    if (mob.classes & mobs::kClassIronGolem) return iron_golem_interact(pi, row, hand, held);
    // ---- Sheep.mobInteract: shears
    if ((mob.classes & mobs::kClassSheep) && item == it::kShears) {
        const entity::Cold* c = ents_.cold(row);
        if ((c && (c->wool & kWoolSheared)) || baby) return Used::kConsume;  // readyForShearing
        shear_sheep(row, held);
        mob_sheared(slot, pi);
        hurt_and_break(pi, hand, 1);
        return Used::kSuccessServer;
    }
    // ...and a dye (#sheep_wool_dyes), of which one that has its wool takes the colour - heard by everybody but the player, whose
    // client made the sound itself; the colour it has already is no more than the end of the click
    if ((mob.classes & mobs::kClassSheep) && gen::tag::has(mobs::kSheepDyes, item) && alive(row)) {
        const entity::Cold* c = ents_.cold(row);
        const u8 wool = c ? c->wool : 0;
        if (!(wool & kWoolSheared)) {
            const item::Patches::Found dye = item::effective(held, item::component::kDye);
            if (dye.state != item::Patches::State::kSet || dye.value.empty() || dye.value[0] > kWoolColor ||
                (wool & kWoolColor) == dye.value[0])
                return Used::kConsume;
            const u8 colour = dye.value[0];
            entity_sound(slot, gen::sound::kItemDyeUse, cb::Sound::kSourcePlayers, 1.0f, 1.0f, pi);
            set_wool(row, colour);
            consume(pi, hand);
            return Used::kSuccess;
        }
    }
    if (mob.classes & mobs::kClassMushroomCow) {
        // ---- MushroomCow.mobInteract: a bowl is filled with its stew, shears make a cow of it
        if (item == it::kBowl && !baby) {
            // ("if (stewEffects != null) ...": one stew with what the flower it was fed does)
            const bool suspicious = ents_.cold(row) && !ents_.cold(row)->stew.empty();
            ItemStack stew = suspicious ? item::suspicious_stew(ents_.cold(row)->stew) : ItemStack(it::kMushroomStew, 1);
            if (suspicious) ents_.make_cold(row).stew.clear();
            filled_result(pi, hand, std::move(stew), false);
            if ((row = ents_.by_slot(slot)) == kNone) return Used::kSuccess;  // (what fell out of a full hand is an entity)
            // "playSound(milkSound, 1.0f, 1.0f)"
            mob_play_sound(row, suspicious ? gen::sound::kEntityMooshroomSuspiciousMilk : gen::sound::kEntityMooshroomMilk, 1.0f,
                           1.0f);
            return Used::kSuccess;
        }
        if (item == it::kShears && !baby) {
            const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
            shear_mooshroom(row, held);
            game_event(events::kShear, x, y, z, pi);  // (by the mooshroom that is no more: MushroomCow.shear converts it first)
            hurt_and_break(pi, hand, 1);
            return Used::kSuccess;
        }
        // ...and a flower is eaten by a brown one that has not had one since its last stew: else it smokes, and the flower stays
        if (const mobs::StewFlower* flower = stew_flower(held); flower && !baby && is_brown(ents_.cold(row))) {
            const bool full = !ents_.cold(row)->stew.empty();
            // "level.sendParticles(particle, getX(), getY(0.5), getZ(), full ? 2 : 4, 0.5, 0.0, 0.5, 0.0, 0.2, 0.0,
            // ALTERNATIVE_WITH_SPEED)": SMOKE - or EFFECT, "SpellParticleOption.create(EFFECT, -1, 1.0f)"
            static constexpr cb::LevelParticles::Spell kWhite{-1, 1.0f};
            cb::LevelParticles puff{full ? gen::particle::kSmoke : gen::particle::kEffect,
                                    false,
                                    false,
                                    ents_.x[row],
                                    ents_.y[row] + static_cast<double>(size_of(row).height) * 0.5,
                                    ents_.z[row],
                                    0.5f,
                                    0.0f,
                                    0.5f,
                                    0.0f,
                                    0.2f,
                                    0.0f,
                                    full ? 2 : 4,
                                    cb::LevelParticles::kAlternativeWithSpeed};
            if (!full) puff.spell = &kWhite;
            if (!full) consume(pi, hand);
            send_particles(puff);
            if (full) return Used::kSuccess;
            u8 value[24];  // (put_varint stores eight bytes, whatever the number's length)
            u8* const end = put_varint(put_varint(put_varint(value, 1), flower->effect), flower->duration);
            ents_.make_cold(row).stew.assign(value, end);
            mob_play_sound(row, gen::sound::kEntityMooshroomEat, 2.0f, 1.0f);
            return Used::kSuccess;
        }
    }
    // ---- AbstractCow.mobInteract: a bucket is filled with its milk
    if ((mob.classes & mobs::kClassAbstractCow) && item == it::kBucket && !baby) {
        // "player.playSound(SoundEvents.COW_MILK, 1.0f, 1.0f)": heard by everybody else - the player's client makes its own.
        play_sound(gen::sound::kEntityCowMilk, cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
        filled_result(pi, hand, ItemStack(it::kMilkBucket, 1));
        return Used::kSuccess;
    }
    // ---- Goat.mobInteract: the same, heard as its own voice has it (getMilkingSound)
    const bool goat = (mob.classes & mobs::kClassGoat) != 0;
    if (goat && item == it::kBucket && !baby) {
        play_sound(screams(row) ? gen::sound::kEntityGoatScreamingMilk : gen::sound::kEntityGoatMilk, cb::Sound::kSourcePlayers,
                   ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
        filled_result(pi, hand, ItemStack(it::kMilkBucket, 1));
        return Used::kSuccess;
    }
    // ---- Armadillo.mobInteract: a brush; and one that hides takes nothing from a hand (server/mobs/mob_armadillo.cpp)
    const bool armadillo = (mob.classes & mobs::kClassArmadillo) != 0;
    if (armadillo)
        if (const Used used = armadillo_interact(pi, row, hand, held); used != Used::kPass) return used;
    // (playEatingSound: its sound variant's - an armadillo's, a sniffer's and a goat's are their classes'; a frog's goes with
    // it, twice as far. A goat's is heard once more - Goat.mobInteract, behind Animal's: "if
    // (interactionResult.consumesAction() && isFood(heldItem)) playEatingSound()" - unless what it ate was the last of the
    // stack, which is no food any more.)
    const auto eats = [&](u32 who) {
        if (UNLIKELY(own_code.eats != nullptr)) return own_code.eats(*this, who);
        if (mob.classes & mobs::kClassSniffer) return sniffer_eats(who);
        if (UNLIKELY(mob.classes & mobs::kClassTamableAnimal)) return tame_eats(who);  // (server/mobs/tame.cpp)
        if (UNLIKELY(mob.classes & mobs::kClassStrider)) {
            // Strider.mobInteract, behind Animal's: "if (hasFood && !isSilent()) level().playSound(null, getX(), getY(), getZ(),
            // STRIDER_EAT, getSoundSource(), 1.0f, 1.0f + (random.nextFloat() - random.nextFloat()) * 0.2f)"
            const float pitch = 1.0f + (random_float() - random_float()) * 0.2f;
            return mob_play_sound(who, gen::sound::kEntityStriderEat, 1.0f, pitch);
        }
        if (armadillo) return make_sound(who, gen::sound::kEntityArmadilloEat);
        if (goat) {
            goat_eats(who);
            const ItemStack& left = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
            if (!left.empty() && is_food(mob, left.item())) goat_eats(who);
            return;
        }
        if (mob.classes &
            mobs::kClassFrog)  // "level().playSound(null, this, SoundEvents.FROG_EAT, SoundSource.NEUTRAL, 2.0f, 1.0f)"
            return entity_sound(ents_.slot[who], gen::sound::kEntityFrogEat, cb::Sound::kSourceNeutral, 2.0f, 1.0f);
        if (const mobs::SoundSet* set = sound_set(who); set && set->eat != mobs::kNoSound) make_sound(who, set->eat);
    };
    // ---- Animal.mobInteract: its food - a grown one falls in love, a young one grows by a tenth of what it lacks
    if ((mob.classes & mobs::kClassAnimal) && !held.empty() && is_food(mob, item)) {
        const bool loving = love_time(row) > 0;
        // "age == 0 && canFallInLove()" (an armadillo that hides is not asked: above; Hoglin.canFallInLove: "!isPacified";
        // ZombieHorse's: "return false")
        if (age == 0 && !loving && !((mob.classes & mobs::kClassHoglin) && hoglin_pacified(row)) &&
            !(mob.classes & mobs::kClassZombieHorse) && (LIKELY(!own_code.may_love) || own_code.may_love(*this, row))) {
            use_up_food(row, pi, hand);  // usePlayerItem (a wolf's rabbit stew leaves its bowl)
            set_in_love(row, pi);
            eats(row);
            return Used::kSuccessServer;
        }
        if (can_age_up(row)) {
            use_up_food(row, pi, hand);
            // "ageUp(getSpeedUpSecondsWhenFeeding(-age), true)": "(int) ((float) (ticksUntilAdult / 20) * 0.1f)"
            age_up(row, static_cast<i32>(static_cast<float>(java_sub(0, age) / 20) * 0.1f), true);
            if ((row = ents_.by_slot(slot)) == kNone) return Used::kSuccess;
            eats(row);
            return Used::kSuccess;
        }
    }
    // ---- AgeableMob.mobInteract: a golden dandelion keeps a young one young, or lets it grow again
    if ((mob.classes & mobs::kClassAgeableMob) && item == it::kGoldenDandelion && baby) {
        // canUseGoldenDandelion: its cooldown, and who takes none
        ai::Mind* m = mind_of(slot);
        if (m && own<AgeableOwn>(*m, mobs::kClassAgeableMob).age_lock_timer == 0 && can_lock_age(ents_.type[row], item)) {
            own<AgeableOwn>(*m, mobs::kClassAgeableMob).age_lock_timer = 40;
            m->bits |= ai::kOwnStep;
            lock_age(pi, row, hand);
            return Used::kSuccess;
        }
    }
    return Used::kPass;
}

// AgeableMob.canUseGoldenDandelion, but for how old the mob is and its cooldown.
bool Game::can_lock_age(u32 type, u32 item) {
    return item == it::kGoldenDandelion && !base::among(mobs::kCannotBeAgeLocked, type);
}

// AgeableMob.setAgeLocked(mob, ...) around its class's setAgeLockedData: "setAgeLocked(!isAgeLocked());
// setAge(getBabyStartAge()); ageLockParticleTimer = 40" - the timer is the caller's -; the flower is used up, one that is kept
// young is kept (setPersistenceRequired), and it is heard - at the block it stands in, by everybody, unless it is silent.
void Game::lock_age(u32 pi, u32 row, u32 hand) {
    entity::Cold& c = ents_.make_cold(row);
    c.bits ^= entity::cold::kAgeLocked;
    const bool locked = (c.bits & entity::cold::kAgeLocked) != 0;
    if (UNLIKELY(ents_.type[row] == entity_type::kTadpole)) {  // (no AgeableMob: "setAge(0)", of the age that counts upwards)
        ents_.dirty[row] |= 1u << ed::tadpole::kAgeLocked;
        set_figure(row, 0);
    } else {
        ents_.dirty[row] |= 1u << ed::ageable_mob::kAgeLocked;
        set_age(row, baby_start_age(ents_.type[row]));
    }
    wake(ents_.slot[row]);
    consume(pi, hand);
    if (locked) ents_.make_cold(row).bits |= entity::cold::kPersistent;
    if (silent(row)) return;
    play_sound(locked ? gen::sound::kItemGoldenDandelionUse : gen::sound::kItemGoldenDandelionUnuse, cb::Sound::kSourcePlayers,
               static_cast<double>(floor_int(ents_.x[row])) + 0.5, static_cast<double>(floor_int(ents_.y[row])) + 0.5,
               static_cast<double>(floor_int(ents_.z[row])) + 0.5, 1.0f, 1.0f);
}

// Animal.actuallyHurt: "resetLove()" - what is hurt is in love no more.
void Game::animal_hurt(u32 row) { reset_love(row); }

}  // namespace server
