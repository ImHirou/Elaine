// SPDX-License-Identifier: GPL-3.0-or-later
// What a mob class does of its own beside its goals and its Brain: a function for each place where vanilla calls a method the
// class overrides. docs/conventions/mob-ai.md, "A class's hooks", is the rule of this file.
//
// A class has its code in a file of its family's (server/mobs/mob_<family>.cpp), as static functions of a
// `template <> struct ClassCode<...>`, which reaches what is the game's own, and hands them over in one constant:
//
//   constinit const ClassHooks kHooksWolf = {.after = ClassCode<Wolf>::after, .attack = ...};
//
// and `"hooks": True` in its entry of tools/mcgen/mobs/<family>.py. A type's hook is that of the class nearest to it that has
// one - as Java finds a method. "super.x()" in one of them is the shared function that is named with each hook below or, where a
// class above has a hook of it too, `above<&ClassHooks::x>(type, mobs::kClassWolf)`. The classes that were ported before there
// were hooks are asked for by their bits in the shared functions themselves; a class has one or the other for a place.
//
// A hook that is missing here is added: a line in its group, a line where vanilla calls the method. A function pointer a mob a
// tick is what a goal costs too (kGoalOps); one that a class has not is a test of a word that every mob of its type shares.
#pragma once

#include <span>

#include "server/mobs/behaviors.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/spawning.hpp"

namespace nbt {
struct Tag;
class Writer;
}  // namespace nbt

namespace server {

// A family's own code: `template <> struct ClassCode<Wolf> { static ... };` (a friend of Game, which only names it).
template <class Family>
struct ClassCode;

// An answer that a class may leave to its super.
enum class Answer : u8 { kSuper, kNo, kYes };
constexpr Answer answer(bool yes) { return yes ? Answer::kYes : Answer::kNo; }

struct ClassHooks {
    // ---- its tick, in the order vanilla has it (mob-ai.md, "The order of a mob's tick")
    // What its tick() does ahead of "super.": where it is, how it moves (`ents_.vx`) and how large it is afterwards is what the
    // rest of its tick goes by. `row` is where the mob is then; false: it is gone. (Of one that rests, too, which wakes if it
    // moves: so what an aiStep counts ahead of "super." while it rests - a fox, since when it has not eaten - is done here.)
    bool (*before)(Game& g, u32 slot, u32& row, ai::Mind& m) = nullptr;
    // What its aiStep() does ahead of "super." - behind its base tick, ahead of its thought and its move: what it does to its
    // body it does to these two, which are what the rest of its tick goes by. (A row that rests has no such tick.)
    void (*acts)(Game& g, u32 row, phys::Motion& m, phys::Body& b) = nullptr;
    // isImmobile: in the place of LivingEntity's, "isDeadOrDying()".
    bool (*immobile)(const Game& g, u32 row) = nullptr;
    // What its goals and controls read of it, where its class has it otherwise this tick (a head that turns further, another
    // malus).
    void (*self)(const Game& g, u32 row, const ai::Mind& m, ai::Self& s) = nullptr;
    // customServerAiStep, behind its navigation - and, where it has a Brain, behind "getBrain().tick(level, this)": what stands
    // behind that in the method is this function's to do, and first of all `XAi.updateActivity(this)`: nobody else does
    // (ai::set_active_to_first_valid: mob-brains.md).
    void (*step)(Game::MobTick& t) = nullptr;
    // Whether its Brain has a tick there at all ("if (isBaby()) getBrain().tick(level, this)"): false, not in this one.
    bool (*brain_ticks)(const Game& g, u32 row) = nullptr;
    // A MoveControl, a LookControl, a JumpControl of its own: tick(). "super." is ai::move_control, ai::look_control,
    // ai::jump_control (ai/control.hpp).
    void (*move_control)(Game::MobTick& t) = nullptr;
    void (*look_control)(Game::MobTick& t) = nullptr;
    void (*jump_control)(Game::MobTick& t) = nullptr;
    // updateControlFlags, in the place of Mob's: the flags its goals may not have (ai::kFlag*). `by`: who steers it
    // (getControllingPassenger; kNone: nobody), `in_boat`: it sits in one. "super." is jockeys::flags_denied.
    u8 (*controls)(const Game& g, u32 row, u32 by, bool in_boat) = nullptr;
    // A BodyRotationControl of its own: clientTick(). `x0`, `z0`: where its tick began. True: done, and nothing of Mob's.
    bool (*turn_body)(Game& g, u32 row, ai::Mind& m, ai::Self& self, double x0, double z0) = nullptr;
    // jumpFromGround, behind LivingEntity's (what a class adds to the push is phys::Steer's): it has just jumped, and has not
    // travelled by it for anybody to see.
    void (*jumped)(Game& g, u32 row) = nullptr;
    // What its aiStep() and tick() do behind "super.". True: its next tick finds something that this one did not - it is not at
    // rest. (Of one that rests, too: what it counts down is counted here.) It may remove the mob.
    bool (*after)(Game& g, u32 slot, u32 row, ai::Mind& m) = nullptr;
    // Where its chunk does not tick nothing of it counts: what it keeps as a pass over the entities goes along (Game::passed_by).
    void (*passed_by)(Game& g, u32 slot, u32 row, ai::Mind& m) = nullptr;

    // ---- how it swims (server/mobs/swimming.cpp; docs/conventions/physics.md, "What swims")
    // travelInWater, of a class that sinks: what it asks beside "getTarget() == null", which `b.keeps_up` answers as it comes -
    // "isMoving()" of a guardian -, and a turtle's home on its way there (`b.has_berth`, `b.berth`).
    void (*swims)(const Game& g, u32 row, const ai::Mind& m, phys::Body& b) = nullptr;
    // wantsToSwim (a drowned's), of one that has its AI: asked as its tick begins (updateSwimming) and as it moves.
    bool (*wants_to_swim)(const Game& g, u32 row, const ai::Mind& m) = nullptr;

    // ---- how it goes
    // isCrouching, isSprinting, isSteppingCarefully, of a class that is ever one of them: `kind` is how this one moves, and each
    // of the three is set in it, as it is now (Kind::crouches, sprints, steps_lightly). Asked as its tick begins and again behind
    // its thought.
    void (*goes)(const Game& g, u32 row, phys::Kind& kind) = nullptr;

    // ---- what is heard of it
    // getAmbientSound, isolated from playAmbientSound: `sound` is what its row or its sound variant says. kNoSound: nothing.
    u32 (*ambient)(Game& g, u32 row, const ai::Mind& m, u32 sound) = nullptr;
    // getHurtSound (`death` false), getDeathSound: `sound` is what the tables or its sound variant say.
    u32 (*hurt_sound)(const Game& g, u32 row, const entity::DamageSource& source, bool death, u32 sound) = nullptr;
    // getVoicePitch: `pitch` is LivingEntity's, drawn.
    float (*pitch)(Game& g, u32 row, float pitch) = nullptr;
    // getSoundSource, where it goes by more than its type (Game::sound_source): a SoundSource's ordinal.
    u32 (*sound_source)(const Game& g, u32 row) = nullptr;
    // playAttackSound: a hit of its own came through (Game::hurt_target).
    void (*attack_sound)(Game& g, u32 row) = nullptr;
    // getSoundVolume, where that is no constant of its class: `volume` is what the tables say.
    float (*volume)(const Game& g, u32 row, float volume) = nullptr;
    // getAmbientSoundInterval: `interval` is its type's.
    i32 (*ambient_interval)(const Game& g, u32 row, i32 interval) = nullptr;

    // ---- what it hears (docs/conventions/game-events.md, "A mob that listens")
    // Its VibrationSystem.Data, in what its class keeps: whoever has this listens, and has the next two; Game::tick_mob_ear(slot,
    // row, m) is its Ticker.tick, called where its tick() has that. (It is made empty with the mind.)
    MobEar* (*ear)(ai::Mind& m) = nullptr;
    // VibrationSystem.User.canReceiveVibration, and onReceiveVibration.
    bool (*can_hear)(Game& g, u32 row, ai::Mind& m, const Told& what) = nullptr;
    void (*heard)(Game& g, u32 row, ai::Mind& m, const Heard& what) = nullptr;
    // handleGameEvent of a GameEventListener it has beside that, which is told at once (Allay.JukeboxListener: of a jukebox that
    // begins, or stops). It makes and removes nothing.
    void (*told)(Game& g, u32 row, ai::Mind& m, const Told& what) = nullptr;

    // ---- a fight
    // canAttack. "super." is asked behind kSuper.
    Answer (*can_attack)(const Game& g, u32 row, u32 target) = nullptr;
    // canBeSeenAsEnemy, beside LivingEntity's, of whom somebody would be after (Game::can_attack): false, nobody may be.
    bool (*seen_as_enemy)(const Game& g, u32 row) = nullptr;
    // considersEntityAsAlly, beside its team's (Game::allied). (What is asked of an owner writes down where it was found.)
    bool (*ally)(Game& g, u32 row, u32 other) = nullptr;
    // hasLineOfSight, ahead of LivingEntity's: false, it sees nobody now. (Its Sensing asks, and what a target is held to.)
    bool (*sees)(const Game& g, u32 row) = nullptr;
    // setTarget, before Mob's - which may be given another, or none (kNone) - and behind it, with whom it was given.
    void (*set_target)(Game& g, u32 row, ai::Mind& m, u32& target) = nullptr;
    void (*target_set)(Game& g, u32 row, ai::Mind& m, u32 target) = nullptr;
    // doHurtTarget, in the place of Mob's: Game::hurt_target is "super.". True: the hit came through.
    bool (*attack)(Game::MobTick& t, u32 target) = nullptr;
    // getAttackBoundingBox, behind Mob's: `box` is that, its reach in it.
    void (*attack_box)(const Game& g, u32 row, world::Aabb& box) = nullptr;
    // blockedByItem, in the place of LivingEntity's: `defender`, a player, kept a blow of its off with what it holds up - all of
    // the `damage` if `fully`. It makes and removes nobody.
    void (*blocked_by_item)(Game& g, u32 row, u32 defender, const entity::DamageSource& source, float damage,
                            bool fully) = nullptr;
    // performRangedAttack
    void (*ranged)(Game::MobTick& t, u32 target, float power) = nullptr;
    // canUseNonMeleeWeapon: what it shoots or holds out, and does not hit with (Game::can_use_non_melee).
    bool (*non_melee)(const Game& g, u32 row, const item::ItemStack& stack) = nullptr;
    // CrossbowAttackMob.setChargingCrossbow: what it shows of it
    void (*charging)(Game& g, u32 row, bool charging) = nullptr;
    // NeutralMob: its anger, which its own state begins with or holds. (Who has one is asked when a player dies, too:
    // forgive_dead_player.) setPersistentAngerEndTime, where others are shown it: `end` is what it is from now on.
    NeutralOwn* (*neutral)(ai::Mind& m) = nullptr;
    void (*anger_ends)(Game& g, u32 row, i64 end) = nullptr;
    // isInvulnerableTo, beside LivingEntity's: true, nothing of this source hurts it.
    bool (*invulnerable)(const Game& g, u32 row, const entity::DamageSource& source) = nullptr;
    // ...and ahead of it: true, what LivingEntity's says of this source is not asked - that no fire hurts its type, that nothing
    // hurts it.
    bool (*vulnerable)(const Game& g, u32 row, const entity::DamageSource& source) = nullptr;
    // ignoreExplosion: true, a blast neither hurts it nor throws it.
    bool (*ignores_explosion)(const Game& g, u32 row) = nullptr;
    // getSecondsToDisableBlocking, in the place of LivingEntity's (what its weapon says): Game::disables_blocking asks.
    float (*disables_blocking)(const Game& g, u32 row) = nullptr;
    // hurtServer, in the place of LivingEntity's: Game::hurt_living is "super." - of what extends Zombie zombie_hurt, of what
    // extends AbstractHorse horse_hurt. True: it was hurt.
    bool (*hurt)(Game& g, u32 row, const entity::DamageSource& source, float damage) = nullptr;
    // actuallyHurt, in the place of LivingEntity's: Game::actually_hurt is "super.".
    void (*actually_hurt)(Game& g, u32 row, const entity::DamageSource& source, float damage) = nullptr;
    // getDamageAfterMagicAbsorb, behind LivingEntity's
    float (*after_magic)(Game& g, u32 row, const entity::DamageSource& source, float damage) = nullptr;
    // setLastHurtByMob, behind LivingEntity's: `by` is who hurt it.
    void (*hurt_by)(Game& g, u32 row, u32 by) = nullptr;
    // knockback(power, xd, zd, source, damage, comesFromEffect), before LivingEntity's: false, that is all.
    bool (*knockback)(Game& g, u32 row, double& power, double& xd, double& zd, const Game::Thrown& by) = nullptr;
    // isInvulnerableToPiercingWeapon, asked of one that nothing hurts (isInvulnerable): false, a spear finds it all the same.
    bool (*spear_proof)(const Game& g, u32 row) = nullptr;
    // causeFallDamage, ahead of LivingEntity's. False: nothing of that.
    bool (*fell)(Game& g, u32 row, double distance) = nullptr;
    // die, ahead of LivingEntity's
    void (*die)(Game& g, u32 row, const entity::DamageSource& source) = nullptr;
    // killedEntity, of whom it killed. False: nothing more of that one's death happens (it is somebody else now).
    bool (*killed)(Game& g, u32 row, u32 dead, const entity::DamageSource& source) = nullptr;
    // dropAllDeathLoot, ahead of LivingEntity's: whatever it is - a young one too - before anything it drops is asked for.
    void (*drops_first)(Game& g, u32 row, const entity::DamageSource& source) = nullptr;
    // dropCustomDeathLoot - while the rule mob_drops holds and of one that is grown (shouldDropLoot): the hook's to ask,
    // `g.mob_drops_` -, dropEquipment - whatever it says -, behind what its table gave and what it wore
    void (*drops)(Game& g, u32 row, const entity::DamageSource& source) = nullptr;
    // getBaseExperienceReward: `points` is what the tables say.
    i32 (*experience)(Game& g, u32 row, i32 points) = nullptr;
    // startSeenByPlayer (`sees`) and stopSeenByPlayer, once that player's client has been told of it. Not of a player that leaves
    // the server, and not as the mob itself goes: `removed` is asked then.
    void (*seen)(Game& g, u32 row, u32 pi, bool sees) = nullptr;
    // remove(reason), before anything of it is gone. `leaves`: it is not destroyed (it goes to another dimension, its chunk is
    // unloaded).
    void (*removed)(Game& g, u32 slot, bool leaves) = nullptr;
    // thunderHit. True: that is all - nothing of Entity's, which is Game::thunder_hit where a class has something behind it.
    bool (*struck)(Game& g, u32 row, u32 bolt) = nullptr;

    // ---- where it is, and who is about it
    // teleport(transition), ahead of Entity's: it is about to be somewhere else, here or in another dimension - as what is sent
    // there, or on what is.
    void (*teleports)(Game& g, u32 row) = nullptr;
    // getWalkTargetValue(pos)
    float (*walk_value)(const Game::MobTick& t, proto::BlockPos pos) = nullptr;
    // canBeCollidedWith(other), of one that is a wall now and not then - `other` kNone: to nobody in particular. It is asked
    // while the game has it among the walls: Game::be_wall, which its class calls wherever that may change.
    bool (*solid)(const Game& g, u32 row, u32 other) = nullptr;
    // getLightLevelDependentMagicValue
    float (*brightness)(const Game& g, u32 row) = nullptr;
    // canBreatheUnderwater, canFreeze, of a type whose tag does not say so already: true, water is air to it; false, no snow is
    // cold to it.
    bool (*breathes_water)(const Game& g, u32 row) = nullptr;
    bool (*freezes)(const Game& g, u32 row) = nullptr;
    // "!removeWhenFarAway(..)": it stays however far everybody is; and requiresCustomPersistence. (Where one comes by itself the
    // table's `stays` is asked, of a type: that is what a new one of it answers.)
    bool (*stays)(const Game& g, u32 row, const ai::Mind& m) = nullptr;
    bool (*persists)(const Game& g, u32 row) = nullptr;
    // checkDespawn, in the place of Mob's. False: it is gone.
    bool (*despawn)(Game& g, u32 slot, u32 row, ai::Mind& m) = nullptr;
    // isSleeping, of what sleeps in no bed: it goes through no portal, no wall smothers it, and who pushes it moves neither
    // (LivingEntity.push(entity)) - in its own turn it pushes who is awake, as anybody does.
    bool (*sleeps)(const Game& g, u32 row) = nullptr;
    // playerTouch: a player whose box, a block wider and half a block higher, touches its. (Player.aiStep.)
    void (*touched)(Game& g, u32 row, u32 pi) = nullptr;
    // isPushable, in the place of LivingEntity's ("isAlive() && !onClimbable()", which kSuper asks); doPush(entity), whatever it
    // is
    // - a boat, too -, ahead of "super.": false, it is not pushed; behind it, of whom it pushed; and push(entity), behind
    // Entity's: `by` pushes it. (The two behind: whether or not that moved anybody. Either may hurt, and remove, whom it likes.)
    Answer (*pushable)(const Game& g, u32 row) = nullptr;
    bool (*push)(Game& g, u32 row, u32 other) = nullptr;
    void (*pushes)(Game& g, u32 row, u32 other) = nullptr;
    void (*pushed)(Game& g, u32 row, u32 by) = nullptr;

    // ---- how it is made, how large it is, its young
    // Its constructor, once its mind is made: nothing of a tag is read yet, and nobody has said what it holds.
    void (*made)(Game& g, ai::Mind& m) = nullptr;
    // finalizeSpawn, in the place of all that is shared: Game::finalize_shared is "super." - of whichever class: AgeableMob's of
    // an animal, Mob's, Zombie's.
    void (*finalize)(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) = nullptr;
    // populateDefaultEquipmentSlots. False: the mob is gone. (Game::populate_equipment asks.)
    bool (*equip)(Game& g, u32 slot, float special) = nullptr;
    // setBaby, of a class that is no AgeableMob and whose young there are (isBaby is Cold::monster's kBabyZombie of each): an egg
    // of its kind, used on one, makes a young one by it (Game::egg_on_mob).
    void (*set_baby)(Game& g, u32 row, bool baby) = nullptr;
    // getDefaultDimensions, of one that has an entity::Cold: whose size is another without anything there to say so makes one
    // (`g.ents_.make_cold(row)` in `made`). Its scale attribute is not in it.
    // (Said to be wider than its type: Game::grew_wider.)
    PoseSize (*size)(const Game& g, u32 row) = nullptr;
    // ...and of what a tag describes and is no entity yet: a spawner looks whether there is room for it.
    PoseSize (*size_to_be)(u32 type, const nbt::Tag& tag) = nullptr;
    // ...and by how much that is its type's, where it is that "scale(factor)": the points it is sat on and sits by go with it
    // (EntityDimensions.scale: "attachments.scale(..)").
    float (*scale)(const Game& g, u32 row) = nullptr;
    // What the physics go by of one that has a size of its own (`size`), behind phys::resize: how it jumps, what is shallow to
    // it.
    void (*body)(const Game& g, u32 row, phys::Kind& kind) = nullptr;
    // ageBoundaryReached: it is grown now, or young again.
    void (*aged)(Game& g, u32 row, bool was_baby) = nullptr;
    // canFallInLove; canMate(partner), of two of a type that are both in love
    bool (*may_love)(const Game& g, u32 row) = nullptr;
    bool (*may_mate)(const Game& g, u32 row, u32 partner) = nullptr;
    // breed, of a BreedGoal of its own, in the place of BreedGoal's: Game::breed is "super.", Game::both_bred the two's rest.
    void (*bred)(Game::MobTick& t, u32 partner) = nullptr;
    // canBreed: a villager's
    bool (*can_breed)(const Game& g, u32 row) = nullptr;
    // getBreedOffspring: what the young one of the two is one of. False: there is none. And the young one, once it is made -
    // before anybody is shown it.
    bool (*offspring)(Game& g, u32 row, u32 partner, Game::Offspring& young) = nullptr;
    void (*born)(Game& g, u32 row, const Game::Offspring& young) = nullptr;
    // onOffspringSpawnedFromEgg(spawner, offspring): the egg of its kind, in the hand of the player `pi`, made `young` of it.
    void (*egg_used)(Game& g, u32 row, u32 pi, u32 young) = nullptr;
    // What readAdditionalSaveData reads **ahead of** "super.readAdditionalSaveData(..)", of the same keys: before the attributes
    // and the health of the tag, which are laid over what this sets.
    void (*loading)(Game& g, u32 row, const nbt::Tag& tag) = nullptr;
    // readAdditionalSaveData, of the keys its class entered (`"saves"`): once the entity is all else its tag says. The tag is
    // there whatever it says - of a plain /summon and of a chunk that has nothing to say of it, too -: a key that is missing is
    // what getIntOr's default is. (With a tag the mob is a new one that is given all of it. What `made` or `loading` showed is
    // shown still: a class whose tag says otherwise, or says nothing, shows here what that comes to.)
    void (*loaded)(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) = nullptr;
    // addAdditionalSaveData. `all`: every key, as a vanilla server writes them (`/data get`); else only what a key that is
    // missing would not be read as.
    void (*write)(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) = nullptr;
    // saveToBucketTag and loadFromBucketTag, of what is not the game's already (server/items/mob_buckets.cpp): into the stack's
    // BUCKET_ENTITY_DATA, and out of it - which is nothing where the stack has none.
    void (*to_bucket)(const Game& g, u32 row, nbt::Writer& w) = nullptr;
    void (*from_bucket)(Game& g, u32 row, const nbt::Tag& tag) = nullptr;

    // ---- what may be tame (TamableAnimal: docs/conventions/taming.md)
    // applyTamingSideEffects, and a setTame of its own ("super.setTame(..); reassessTameGoals()"): behind the flag, which says by
    // now what it is. `side_effects`: it became so in the world, or is read of a tag that names no owner - else (a tag that names
    // one) only what goes by the flag is done, for the tag has said the rest. It is run too for one that was so already.
    void (*tamed)(Game& g, u32 row, bool side_effects) = nullptr;
    // wantsToAttack(target, owner). (canAttack - not its owner - is asked before it: TargetGoal.canAttack.)
    bool (*wants_to_attack)(const Game& g, u32 row, u32 target, u32 owner) = nullptr;
    // canFlyToOwner: it is put beside its owner on leaves too.
    bool (*flies_to_owner)(const Game& g, u32 row) = nullptr;

    // ---- a hand on it, and what it takes up
    // mobInteract. True: `used` is the answer; false: Animal's, AgeableMob's, Mob's are asked. Where the method goes on behind
    // "super.mobInteract(player, hand)", that is Game::mob_interact_shared.
    bool (*interact)(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) = nullptr;
    // playEatingSound, where that is not the eating sound of its sound variant
    void (*eats)(Game& g, u32 row) = nullptr;
    // usePlayerItem, where it is its own: true, it has taken what it takes out of the hand; false, Mob's is run.
    bool (*use_item)(Game& g, u32 row, u32 pi, u32 hand) = nullptr;
    // ate: what an EatBlockGoal ends in, behind Mob's
    void (*ate)(Game& g, u32 row) = nullptr;
    // applyImplicitComponents, of what the stack it is made of says of its class (Game::take_stack_components)
    void (*components)(Game& g, u32 row, const item::ItemStack& stack) = nullptr;
    // Consumable.OverrideConsumeSound.getConsumeSound: what is heard of it as it eats or drinks this in its hand
    u32 (*consumes)(const Game& g, u32 row, const item::ItemStack& stack) = nullptr;
    // setCustomName, of one that was named by a tag of a player's or by the stack of its egg
    void (*named)(Game& g, u32 row) = nullptr;
    // canReplaceCurrentItem: would it have what it `found` in the place of what it has in this slot? "super." is
    // pickup::can_replace.
    Answer (*replaces)(const Game& g, u32 row, const item::ItemStack& found, const item::ItemStack& current, u32 slot) = nullptr;
    // wantsToPickUp, canHoldItem; and pickUpItem in the place of Mob's - `item`: the slot of the ItemEntity. True: it took of it.
    Answer (*wants)(const Game& g, u32 row, const item::ItemStack& stack) = nullptr;
    // canPickUpLoot, where it is not the flag: asked where Mob.aiStep asks it, for its tag, and by a Brain that sends it after an
    // item (GoToWantedItem). getPickupReach: how far up and down (Mob's is a block to each side, and nought).
    bool (*picks_up)(const Game& g, u32 row) = nullptr;
    double (*pickup_reach)(const Game& g, u32 row) = nullptr;
    Answer (*can_hold)(const Game& g, u32 row, const item::ItemStack& stack) = nullptr;
    // getPreferredWeaponType: the items of its tag, by id; empty: "return null".
    std::span<const unsigned short> (*preferred_weapon)(const Game& g, u32 row) = nullptr;
    bool (*pick_up)(Game& g, u32 slot, u32 item) = nullptr;
    // InventoryCarrier.getInventory: the stacks it carries, as its brain's dump tells them (what falls of them as it dies is
    // `drops`')
    std::span<const item::ItemStack> (*inventory)(const Game& g, u32 row) = nullptr;
    // getSlot(300 + i), of a class that has it: the stacks that are its slots from 300 on, where a command reads and sets them
    // (Game::Slots)
    std::span<item::ItemStack> (*slots)(Game& g, u32 row) = nullptr;
    // equipmentHasChanged(previous, current), of a slot: false, whoever sees it is told nothing of another stack there, and what
    // that gives its attributes it has not
    bool (*other_equipment)(const item::ItemStack& was, const item::ItemStack& now) = nullptr;
    // canDispenserEquipIntoSlot(slot). "super." is Mob's: canPickUpLoot().
    Answer (*dispenser_slot)(const Game& g, u32 row, u32 slot) = nullptr;

    // ---- what it wears (docs/conventions/riding.md, "What it wears")
    // canUseSlot. "super.", behind kSuper: any slot.
    Answer (*can_use_slot)(const Game& g, u32 row, u32 slot) = nullptr;
    // getEquipSound, of what is put into the slot it is made for: `sound` is "equippable.equipSound()".
    u32 (*equip_sound)(const Game& g, u32 row, u32 slot, u32 sound) = nullptr;
    // collectEquipmentChanges, ahead of LivingEntity's: what it holds and wears was `before` (null: nothing yet, it has just
    // come) and is `now`, by EquipmentSlot. It sets no equipment, makes and removes nobody.
    void (*equipped)(Game& g, u32 row, const item::ItemStack* before, const item::ItemStack* now) = nullptr;

    // ---- who rides it, and who leads it (docs/conventions/riding.md, leashes.md)
    // tickRidden, whole: the player `driver` steers it (Game::turn_ridden: how it is turned by that).
    void (*ridden)(Game& g, u32 row, u32 driver) = nullptr;
    // addPassenger, removePassenger, behind Entity's: `rider` sits on it now, or no more. (Not of who leaves with its chunk; a
    // player who quits gets off as any other.)
    void (*boarded)(Game& g, u32 row, u32 rider) = nullptr;
    void (*got_off)(Game& g, u32 row, u32 rider) = nullptr;
    // PlayerRideableJumping's canJump and handleStartJump(power, which is over nought): a class has both or neither.
    // (handleStopJump is empty in every class that has it.)
    bool (*can_jump)(const Game& g, u32 row) = nullptr;
    void (*jump)(Game& g, u32 row, i32 power) = nullptr;
    // HasCustomInventoryScreen.openCustomInventoryScreen, for the player who sits on it and asks (Game::open_mount_screen)
    void (*open_screen)(Game& g, u32 row, u32 pi) = nullptr;
    // canBeLeashed, of a class whose row in gen::leashes says that it goes by what the mob is at (kCanUnlessAngry)
    bool (*can_be_leashed)(const Game& g, u32 row) = nullptr;
    // notifyLeashHolder: `led`, whose lead it holds, says so in every tick of its own.
    void (*leads)(Game& g, u32 row, u32 led) = nullptr;
    // onElasticLeashPull, behind Leashable's: the lead that it is on itself has pulled it.
    void (*pulled)(Game& g, u32 row, ai::Mind& m) = nullptr;

    // ---- what an operator is told of it
    // registerDebugValues, of the one value its class registers beside Mob's: written into `out` as its codec has it - and which
    // minecraft:debug_subscription it is of (one of Game::kOwnDebug). It has one always. Asked while somebody has asked for one
    // of those (Game::tell_minds).
    u32 (*debug)(const Game& g, u32 row, const ai::Mind& m, base::ByteBuf& out) = nullptr;
};

// `constinit const ClassHooks kHooks<Class>` of every class that has "hooks" (gen::mobs: MOBS_HOOKED_CLASSES).
#define MOBS_DECLARE_HOOKS(Class) extern const ClassHooks kHooks##Class;
MOBS_HOOKED_CLASSES(MOBS_DECLARE_HOOKS)
#undef MOBS_DECLARE_HOOKS

// By gen::mobs::kMobOf[type], each hook the nearest class's; and one row more, of nothing, for a type that has no mind.
struct TypeHooks {
    ClassHooks of[std::size(mobs::kMobs) + 1];
    TypeHooks();
};
extern const TypeHooks kTypeHooks;
ALWAYS_INLINE const ClassHooks& hooks_of(u32 type) {
    const u32 mob = mobs::kMobOf[type];
    return kTypeHooks.of[LIKELY(mob != mobs::kNoMob) ? mob : std::size(mobs::kMobs)];
}
// The hooks of one class; those of none, for a class that has none.
const ClassHooks& class_hooks(u32 cls);
// "super.x()" from a class that has the hook to the next class above it that has it too: null where none has - then it is the
// shared function's.
template <auto kHook>
auto above(u32 type, mobs::Class cls) {
    const unsigned char* const chain = mobs::kChain[mobs::kMobOf[type]];
    bool past = false;
    for (u32 i = 0; i < mobs::kMaxChain && chain[i] != mobs::kNoClass; ++i) {
        if (past)
            if (const auto fn = class_hooks(chain[i]).*kHook) return fn;
        past |= chain[i] == cls.number;
    }
    return decltype(class_hooks(0).*kHook){};
}

}  // namespace server
