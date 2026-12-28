// SPDX-License-Identifier: GPL-3.0-or-later
// The right button on an entity (26.3): ServerGamePacketListenerImpl.handleInteract, Player.interactOn,
// Mob.interact with what comes before a mob's own answer (checkAndHandleImportantInteractions: a name tag, a
// spawn egg), and what an item does to what lives (ItemStack.interactLivingEntity: NameTagItem).
// What the mob itself makes of the hand is its classes' (Game::mob_interact, server/mobs/mob_animals.cpp).
//
// What is NOT here:
//   * what is no mob, but a boat, a cart, a stand, a knot and what hangs.
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/records/criteria.hpp"

#include "entity/variants.hpp"
#include "item/codec.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;

// handleInteract. The player crouches or not as the packet says; then, of an entity within reach, what the
// hand does to it - and the arm swings where that was something (SUCCESS: the client swung its own, the
// others are shown; SUCCESS_SERVER: it is shown too). Before the arm the click is told of
// (PLAYER_INTERACTED_WITH_ENTITY), with the stack as it was before anything was done with it. (Of whom it took away - into a
// bucket - vanilla's trigger still has the object: here it is told of nobody. No advancement of the jar's asks for one of those.)
void Game::on_interact(u32 pi, const sb::Interact& i) {
    Player& p = players_[pi];
    if (!client_loaded(p)) return;
    acted(pi);
    const u32 row = named_by(pi, i.id);
    p.shift = i.secondary;  // "player.setShiftKeyDown(packet.usingSecondaryAction())"
    ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);
    if (row == kNone || row == pi) return;
    if (UNLIKELY(!in_border(block_of_target(row, kNone)))) return;  // "getWorldBorder().isWithinBounds(target.blockPosition())"
    if (!within_entity_reach(pi, row, 3.0)) return;  // isWithinEntityInteractionRange(target.getBoundingBox(), 3.0)
    const bool heard = Criteria::heard(*this, pi, trigger::kPlayerInteractedWithEntity);
    const entity::Handle target = ents_.handle(row);
    ItemStack with;  // "ItemStack usedItemStack = tool.copy()"
    if (heard) with = i.hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    // (usedItemStack.getInteractAnimation(), of the stack as it was)
    const proto::Swing how = (i.hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand]).interact_swing();
    without_item_ = false;
    const Used used = interact_on(pi, row, i.hand, i.y);
    // "if (result instanceof InteractionResult.Success success)": SUCCESS, SUCCESS_SERVER and CONSUME. "awardedForStack =
    // success.wasItemInteraction() ? usedItemStack : ItemStack.EMPTY"
    if (heard && (used == Used::kSuccess || used == Used::kSuccessServer || used == Used::kConsume))
        Criteria::player_interacted_with_entity(*this, pi, without_item_ ? ItemStack() : with, ents_.resolve(target));
    if (used == Used::kSuccess || used == Used::kSuccessServer) swing_for_use(pi, i.hand, how, used == Used::kSuccessServer);
}

// Player.interactOn: Entity.interact first - of a mob, Mob.interact - and, where that passes, what the stack in
// the hand does to something that lives. A spectator does nothing to anything, but it may look into what holds something.
// `y`: how far over its feet it was clicked.
Game::Used Game::interact_on(u32 pi, u32 row, u32 hand, double y) {
    Player& p = players_[pi];
    if (p.spectator()) {  // "if (entity instanceof MenuProvider menuProvider) openMenu(menuProvider); return PASS": it looks into
        open_hold(pi, row);  // a boat or a cart that holds something, where nobody else is told of it
        return Used::kPass;
    }
    // "if (getCooldowns().isOnCooldown(itemStack)) return PASS"
    if (on_cooldown(p, hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand])) return Used::kPass;
    const u32 slot = ents_.slot[row];
    if (entity::is_boat(ents_.type[row])) {
        // AbstractBoat.interact begins with "super.interact(player, hand, location)": it can be put on a lead, once
        // Game::can_be_leashed lets it. (A cart's, a frame's, a cushion's do not ask Entity's.)
        if (const Used used = leash_interact(pi, row, hand); used != Used::kPass) return used;
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
        return boat_interact(pi, row, hand);  // server/entities/boats.cpp
    }
    if (entity::is_cart(ents_.type[row])) return cart_interact(pi, row, hand);  // server/entities/minecarts.cpp
    if (UNLIKELY(row >= players_.size() && hangs(row)))                         // (server/entities/hanging.cpp; a painting: PASS)
        return entity::is_frame(ents_.type[row])                      ? use_frame(pi, row, hand)
               : ents_.type[row] == entity_type::kCushion && !p.shift ? sit_on_cushion(pi, row)
                                                                      : Used::kPass;
    if (UNLIKELY(ents_.type[row] == entity_type::kArmorStand))  // (server/entities/armor_stands.cpp)
        if (const Used used = use_armor_stand(pi, row, hand, y); used != Used::kPass) return used;
    // Mob.interact, where the answer is one that consumes the action: "gameEvent(GameEvent.ENTITY_INTERACT, player)".
    const auto told = [&](Used used) {
        if (const u32 now = ents_.by_slot(slot); used != Used::kFail && now != kNone)
            game_event_of(events::kEntityInteract, now, pi);
        return used;
    };
    // Mob.interact: "if (!isAlive()) return PASS"; a name tag and a spawn egg come before the mob's own answer.
    if (entity_type::kInfo[ents_.type[row]].mob && row >= players_.size()) {
        // CamelHusk.interact, AbstractNautilus.interact: "setPersistenceRequired()", whatever comes of the hand - and then Mob's.
        if (const u32 type = ents_.type[row];
            UNLIKELY(type == entity_type::kCamelHusk || type == entity_type::kNautilus || type == entity_type::kZombieNautilus))
            ents_.make_cold(row).bits |= entity::cold::kPersistent;
        if (dead_or_dying(row)) return Used::kPass;
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (!held.empty() && held.item() == gen::item::kNameTag) {
            if (const Used used = name_with_tag(pi, row, hand); used != Used::kPass) return told(used);
        } else if (!held.empty() && held.info().kind == gen::item_kind::kSpawnEgg) {
            // (SUCCESS_SERVER where one was made; where none was, PASS - and the mob is asked.)
            if (const Used used = egg_on_mob(pi, row, hand); used != Used::kPass) return told(used);
        }
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
        // "InteractionResult superReaction = super.interact(player, hand, location); if (superReaction != PASS) return
        // superReaction": Entity's, which tells of itself - a lead (server/entities/leashes.cpp), and what shears take of what
        // it wears: they cut the leads first, and where there are none nothing else of a lead's is asked of shears.
        if (const Used used = leash_interact(pi, row, hand); used != Used::kPass) return used;
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
        if (const Used used = shear_equipment(pi, row, hand); used != Used::kPass) return used;
        // Mob.interact: "if (interactionResult.consumesAction()) return interactionResult; return PASS" - and Player.interactOn
        // goes on to the stack of a click that its class let pass, whoever above that was not asked (kFail).
        if (const Used used = mob_interact(pi, row, hand); used != Used::kPass && used != Used::kFail) {
            // Hoglin.mobInteract: "if (interactionSucceeded.consumesAction()) setPersistenceRequired()" - one that was fed stays.
            if ((row = ents_.by_slot(slot)) != kNone && ents_.type[row] == entity_type::kHoglin)
                ents_.make_cold(row).bits |= entity::cold::kPersistent;
            return told(used);
        }
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
    } else {
        const bool knot = UNLIKELY(ents_.type[row] == entity_type::kLeashKnot);
        if (const Used used = knot ? knot_interact(pi, row, hand) : leash_interact(pi, row, hand); used != Used::kPass)
            return used;
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
    }
    // "if (!itemStack.isEmpty() && entity instanceof LivingEntity) itemStack.interactLivingEntity(this, entity, hand)"
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (held.empty() || !living(row)) return Used::kPass;
    // ("gameEvent(ENTITY_INTERACT, entity.position(), Context.of(this))": the same, of what the stack does.)
    const auto by_stack = [&](Used used) { return used == Used::kPass ? used : told(used); };
    if (const Used used = equip_on_target(pi, row, hand); used != Used::kPass) return told(used);
    if (held.item() == gen::item::kNameTag) return by_stack(name_with_tag(pi, row, hand));
    return Used::kPass;
}

// NameTagItem.interactLivingEntity: a tag that has a name gives it to what it is used on - of a type that is
// saved, so no player - and a mob that has a name is kept (setPersistenceRequired). One tag less.
Game::Used Game::name_with_tag(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const item::Patches::Found name = item::effective(held, item::component::kCustomName);
    if (name.state != item::Patches::State::kSet || name.value.empty() || row < players_.size()) return Used::kPass;
    if (!may_use(pi, held)) return Used::kFail;
    if (alive(row)) {
        entity::Cold& c = ents_.make_cold(row);
        if (!std::ranges::equal(c.name, name.value)) {  // (SynchedEntityData.set tells nobody of the value there was before)
            c.name.assign(name.value.begin(), name.value.end());
            ents_.dirty[row] |= 1u << ed::entity::kCustomName;
            tracker_.answers_for(row);
        }
        if (entity_type::kInfo[ents_.type[row]].mob) c.bits |= entity::cold::kPersistent;
        mob_named(row);     // (its class's setCustomName: a vindicator's)
        consume(pi, hand);  // "itemStack.shrink(1)" - and Player.interactOn gives a creative player its count back
    }
    return Used::kSuccess;
}

// SpawnEggItem.spawnOffspringFromSpawnEgg: the egg of a mob's own kind, used on it, makes a young one of it
// where it stands, looking nowhere ("snapTo(pos.x(), pos.y(), pos.z(), 0.0f, 0.0f)"), with the egg's name. Of an
// AgeableMob, what its class makes of itself and itself (getBreedOffspring); of any other, a new one of its type
// ("type.create(level, EntitySpawnReason.SPAWN_ITEM_USE)": no finalizeSpawn, so nothing of a zombie's is drawn) -
// and then "offspring.setBaby(true); if (!offspring.isBaby()) return Optional.empty()": of the ported classes only
// Zombie's (and so its subclasses'), Zoglin's and what a class has a hook for - Piglin's (ClassHooks::set_baby) - make one young,
// Mob's own does nothing, and of a creeper, a skeleton, a golem, a piglin brute nothing is made - nor of a frog, which is an
// AgeableMob that is never young (canBeABaby). PASS where nothing was made, and the mob is asked; SUCCESS_SERVER where something
// was.
Game::Used Game::egg_on_mob(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const EggType egg = egg_type(held);
    const u32 type = ents_.type[row];
    if (!egg.ok || egg.type != type) return Used::kPass;  // spawnsEntity(stack, type)
    const u8 mi = mobs::kMobOf[type];
    if (mi == mobs::kNoMob) return Used::kPass;
    const mobs::Mob& mob = mobs::kMobs[mi];
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const bool ageable = (mob.classes & mobs::kClassAgeableMob) != 0;
    // (Of a class that says itself what its young one is, that is known once it is drawn.)
    const bool says = ageable && hooks_of(type).offspring != nullptr;
    const auto its_own = hooks_of(type).set_baby;
    if (ageable ? !says && (mob.offspring == mobs::kNoOffspring || !can_be_baby(mob.offspring))
                : !(mob.classes & (mobs::kClassZombie | mobs::kClassZoglin)) && !its_own)
        return Used::kPass;
    // Both end in EntityType.create: "if (!request.ignoreChecks() && !canSpawn(level)) return null" - in peace, no
    // monster - before anything is drawn. (The getBreedOffspring of Cow, Sheep, Chicken, Pig, MushroomCow, Armadillo,
    // Camel, Hoglin, Sniffer, Goat, Frog and Nautilus: "EntityTypes.<its type>.create(level, EntitySpawnReason.BREEDING)" first.)
    if ((!says && !can_spawn(ageable ? mob.offspring : type)) || ents_.full()) return Used::kPass;
    if (!may_use(pi, held)) return Used::kFail;
    const u32 its = ents_.slot[row];
    u32 slot;
    if (ageable) {
        const Offspring young = offspring_of(row, row);
        const u32 what = young.type != ~0u ? young.type : mob.offspring;
        if (says && (what == mobs::kNoOffspring || !can_be_baby(what) || !can_spawn(what))) return Used::kPass;
        slot = spawn_offspring(what, x, y, z, young);
    } else {
        slot = summon(type, x, y, z, 0.0f);
        const u32 baby = ents_.by_slot(slot);
        if (its_own)
            its_own(*this, baby, true);
        else if (mob.classes & mobs::kClassZombie)
            set_baby_zombie(baby, true);
        else
            set_baby_zoglin(baby, true);
    }
    // applyComponentsFromItemStack, over what getBreedOffspring drew. No tag of the egg's is loaded here.
    take_stack_components(ents_.by_slot(slot), held);
    consume(pi, hand);  // "spawnEggStack.consume(1, player)": a creative player keeps it
    // Mob.checkAndHandleImportantInteractions: "offspring.ifPresent(o -> onOffspringSpawnedFromEgg(player, o))" - of a
    // zombie (Zombie's: "offspring.setCanPickUpLoot(random.nextFloat() < 0.55f * difficultyModifier)", the parent's
    // draw, at the young one's block); Mob's does nothing.
    if (mob.classes & mobs::kClassZombie) {
        const u32 baby = ents_.by_slot(slot);
        const BlockPos at{floor_int(x), floor_int(y), floor_int(z)};
        entity::Cold& c = ents_.make_cold(baby);
        const bool loot = random_float() < 0.55f * special_multiplier(at);
        c.bits = static_cast<u16>(loot ? c.bits | entity::cold::kPickUpLoot : c.bits & ~entity::cold::kPickUpLoot);
    }
    if (const auto fn = hooks_of(type).egg_used; UNLIKELY(fn != nullptr)) fn(*this, ents_.by_slot(its), pi, ents_.by_slot(slot));
    return Used::kSuccessServer;
}

i32 Game::stack_id(const ItemStack& stack, u32 component, u32 bound) {
    const item::Patches::Found f = item::effective(stack, component);
    if (f.state != item::Patches::State::kSet || f.value.empty()) return -1;
    Reader r(f.value);
    const u32 v = r.varint();  // (the id of a registry's entry, or of an enum's constant: held to `bound` when decoded)
    return r.ok && v < bound ? static_cast<i32>(v) : -1;
}

// Entity.applyComponentsFromItemStack(stack), of a mob an egg makes: over what finalizeSpawn, or its parent, gave it, and
// under the egg's own tag, which is loaded behind it (load_over). applyImplicitComponents: Entity's own (name_after_stack)
// and, of the ported classes that have one: Cow, Pig and Chicken take "<kind>/variant" and "<kind>/sound_variant", Wolf and Cat
// their two and "<kind>/collar", Horse "horse/variant", MushroomCow "mooshroom/variant", Frog "frog/variant", ZombieNautilus
// "zombie_nautilus/variant", Sheep "sheep/color" ("setColor": its wool stays shorn or not), Fox "fox/variant", Shulker
// "shulker/color" ("setVariant(Optional.of(color))"), Villager and ZombieVillager "villager/variant", and the seven that go into
// a bucket theirs. (A class may have its own among its hooks: ClassHooks::components, which asks Game::stack_id.)
void Game::take_stack_components(u32 row, const ItemStack& stack) {
    namespace co = item::component;
    const auto value = [&](u32 component, u32 bound) { return stack_id(stack, component, bound); };
    if (name_after_stack(row, stack)) mob_named(row);  // (its class's setCustomName: a vindicator's)
    if (const auto fn = hooks_of(ents_.type[row]).components; UNLIKELY(fn != nullptr)) return fn(*this, row, stack);
    u32 variant = co::kCount, sound = co::kCount, variants = 0, sounds = 0;
    switch (ents_.type[row]) {
        case entity_type::kCow:
            variant = co::kCowVariant, sound = co::kCowSoundVariant;
            variants = reg::cow_variant::count(), sounds = reg::cow_sound_variant::count();
            break;
        case entity_type::kPig:
            variant = co::kPigVariant, sound = co::kPigSoundVariant;
            variants = reg::pig_variant::count(), sounds = reg::pig_sound_variant::count();
            break;
        case entity_type::kChicken:
            variant = co::kChickenVariant, sound = co::kChickenSoundVariant;
            variants = reg::chicken_variant::count(), sounds = reg::chicken_sound_variant::count();
            break;
        case entity_type::kWolf:
            variant = co::kWolfVariant, sound = co::kWolfSoundVariant;
            variants = reg::wolf_variant::count(), sounds = reg::wolf_sound_variant::count();
            if (const i32 collar = value(co::kWolfCollar, 16); collar >= 0) ents_.set_shown(row, ed::wolf::kCollarColor, collar);
            break;
        case entity_type::kMooshroom: variant = co::kMooshroomVariant, variants = std::size(entity::kMooshroomNames); break;
        case entity_type::kFrog: variant = co::kFrogVariant, variants = reg::frog_variant::count(); break;
        case entity_type::kCat:
            if (const i32 colour = value(co::kCatCollar, 16); colour >= 0) ents_.set_shown(row, ed::cat::kCollarColor, colour);
            variant = co::kCatVariant, sound = co::kCatSoundVariant;
            variants = reg::cat_variant::count(), sounds = reg::cat_sound_variant::count();
            break;
        case entity_type::kZombieNautilus:
            variant = co::kZombieNautilusVariant, variants = reg::zombie_nautilus_variant::count();
            break;
        // Horse.setVariant, Llama.setVariant: its coat - of a horse the low byte alone, its markings stay.
        case entity_type::kHorse:
            if (const i32 coat = value(co::kHorseVariant, 7); coat >= 0) {
                const entity::Cold* c = ents_.cold(row);
                ents_.set_horse_variant(row, coat | ((c ? c->horse_variant : 0) & ~255));
            }
            return;
        case entity_type::kLlama:
        case entity_type::kTraderLlama:
            if (const i32 coat = value(co::kLlamaVariant, 4); coat >= 0) ents_.set_horse_variant(row, coat);
            return;
        case entity_type::kVillager:
        case entity_type::kZombieVillager:
            if (const i32 kind = value(co::kVillagerVariant, proto::gen::villager_type::kCount); kind >= 0)
                settle_villager(row, static_cast<u32>(kind));
            return;
        case entity_type::kSheep: {
            const entity::Cold* c = ents_.cold(row);
            if (const i32 colour = value(co::kSheepColor, 16); colour >= 0)
                set_wool(row, static_cast<u8>(((c ? c->wool : 0) & 16) | colour));
            return;
        }
        case entity_type::kFox:  // Fox.setVariant: red, or white
            if (const i32 kind = value(co::kFoxVariant, 2); kind >= 0) ents_.set_shown(row, ed::fox::kType, kind);
            return;
        case entity_type::kShulker: {
            const i32 colour = value(co::kShulkerColor, 16);
            if (colour < 0) return;
            ents_.make_cold(row).variant = static_cast<u8>(colour + 1);
            ents_.dirty[row] |= 1u << ed::shulker::kColor;
            return;
        }
        default: return take_bucketed_components(row, stack);  // (who goes into a bucket: server/items/mob_buckets.cpp)
    }
    if (const i32 v = value(variant, variants); v >= 0) set_variant(row, static_cast<u32>(v));
    if (sound != co::kCount)
        if (const i32 v = value(sound, sounds); v >= 0) set_sound_variant(row, static_cast<u32>(v));
}

// Sheep.mobInteract, of an item of #sheep_wool_dyes and a sheep that has its wool: it takes the colour that the stack dyes in -
// one of it less - and it is heard by everybody but the player, whose client made the sound itself. CONSUME of the colour it
// has, and of a stack that has lost its own.
Game::Used Game::dye_sheep(u32 pi, u32 row, u32 hand) {
    const Inventory& inv = players_[pi].menu.inv;
    const item::Patches::Found dye =
        item::effective(hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand], item::component::kDye);
    if (dye.state != item::Patches::State::kSet || dye.value.empty() || dye.value[0] > 15) return Used::kConsume;
    const entity::Cold* c = ents_.cold(row);
    const u8 wool = c ? c->wool : 0;
    if ((wool & 15) == dye.value[0]) return Used::kConsume;  // "getColor() == dyeColor"
    entity_sound(ents_.slot[row], gen::sound::kItemDyeUse, cb::Sound::kSourcePlayers, 1.0f, 1.0f, pi);
    set_wool(row, static_cast<u8>((wool & 16) | dye.value[0]));
    consume(pi, hand);
    return Used::kSuccess;
}

}  // namespace server
