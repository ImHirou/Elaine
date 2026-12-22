// SPDX-License-Identifier: GPL-3.0-or-later
// The right button on an entity (26.3): ServerGamePacketListenerImpl.handleInteract, Player.interactOn,
// Mob.interact with what comes before a mob's own answer (checkAndHandleImportantInteractions: a name tag, a
// spawn egg), and what an item does to what lives (ItemStack.interactLivingEntity: NameTagItem, DyeItem).
// What the mob itself makes of the hand is its classes' (Game::mob_interact, server/mobs/mob_animals.cpp).
//
// What is NOT here:
//   * Entity.interact: a leash put on, taken off or cut, what shears take of what a mob wears;
//   * what is no mob - an armor stand's slots, a boat or a minecart to board, a frame's item, a villager's trades;
//   * a spawn egg on a mob whose class is not ported - an AgeableMob's young one is made by getBreedOffspring, a
//     drowned's, a zombie villager's or a piglin's by EntityType.create and its class's setBaby -, and what else an
//     item does to something that lives (a saddle, a lead);
//   * the advancement of whoever interacted (PLAYER_INTERACTED_WITH_ENTITY), game events.
#include "server/mobs/goals.hpp"

#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;

// handleInteract. The player crouches or not as the packet says; then, of an entity within reach, what the
// hand does to it - and the arm swings where that was something (SUCCESS: the client swung its own, the
// others are shown; SUCCESS_SERVER: it is shown too).
void Game::on_interact(u32 pi, const sb::Interact& i) {
    Player& p = players_[pi];
    if (!client_loaded(p)) return;
    acted(pi);
    const u32 row = ents_.by_net_id(i.id);  // Level.getEntityOrPart
    p.shift = i.secondary;                  // "player.setShiftKeyDown(packet.usingSecondaryAction())"
    ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);
    if (row == kNone || row == pi) return;
    if (!within_entity_reach(pi, row, 3.0)) return;  // isWithinEntityInteractionRange(target.getBoundingBox(), 3.0)
    const Used used = interact_on(pi, row, i.hand);
    if (used == Used::kSuccess || used == Used::kSuccessServer) swing(pi, i.hand, {}, used == Used::kSuccessServer);
}

// Player.interactOn: Entity.interact first - of a mob, Mob.interact - and, where that passes, what the stack in
// the hand does to something that lives. A spectator does nothing to anything.
Game::Used Game::interact_on(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    if (p.spectator()) return Used::kPass;
    const u32 slot = ents_.slot[row];
    // Mob.interact: "if (!isAlive()) return PASS"; a name tag and a spawn egg come before the mob's own answer.
    if (entity_type::kInfo[ents_.type[row]].mob && row >= players_.size()) {
        if (dead_or_dying(row)) return Used::kPass;
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (!held.empty() && held.item() == gen::item::kNameTag) {
            if (const Used used = name_with_tag(pi, row, hand); used != Used::kPass) return used;
        } else if (!held.empty() && held.info().kind == gen::item_kind::kSpawnEgg) {
            // (SUCCESS_SERVER where one was made; where none was, PASS - and the mob is asked.)
            if (const Used used = egg_on_mob(pi, row, hand); used != Used::kPass) return used;
        }
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
        if (const Used used = mob_interact(pi, row, hand); used != Used::kPass) {
            // Hoglin.mobInteract: "if (interactionSucceeded.consumesAction()) setPersistenceRequired()" - one that was fed stays.
            if (used != Used::kFail && (row = ents_.by_slot(slot)) != kNone && ents_.type[row] == entity_type::kHoglin)
                ents_.make_cold(row).bits |= entity::cold::kPersistent;
            return used;
        }
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
    }
    // "if (!itemStack.isEmpty() && entity instanceof LivingEntity) itemStack.interactLivingEntity(this, entity, hand)"
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (held.empty() || !living(row)) return Used::kPass;
    if (held.item() == gen::item::kNameTag) return name_with_tag(pi, row, hand);
    if (item::default_of(held.item(), item::component::kDye).has) return dye_sheep(pi, row, hand);
    return Used::kPass;
}

// NameTagItem.interactLivingEntity: a tag that has a name gives it to what it is used on - of a type that is
// saved, so no player - and a mob that has a name is kept (setPersistenceRequired). One tag less.
Game::Used Game::name_with_tag(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const item::Patches::Found name = item::effective(held, item::component::kCustomName);
    if (name.state != item::Patches::State::kSet || name.value.empty() || row < players_.size()) return Used::kPass;
    if (alive(row)) {
        entity::Cold& c = ents_.make_cold(row);
        c.name.assign(name.value.begin(), name.value.end());
        ents_.dirty[row] |= 1u << ed::entity::kCustomName;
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
// Zombie's (and so its subclasses') and Zoglin's setBaby make one young, Mob's own does nothing, and of a creeper,
// a skeleton, a golem nothing is made - nor of a frog, which is an AgeableMob that is never young (canBeABaby).
// (Piglin's would too: not ported.) PASS where nothing was made, and the mob is asked; SUCCESS_SERVER where something was.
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
    if (ageable ? mob.offspring == mobs::kNoOffspring || !can_be_baby(mob.offspring)
                : !(mob.classes & (mobs::kClassZombie | mobs::kClassZoglin)))
        return Used::kPass;
    // Both end in EntityType.create: "if (!request.ignoreChecks() && !canSpawn(level)) return null" - in peace, no
    // monster - before anything is drawn. (The getBreedOffspring of Cow, Sheep, Chicken, Pig, MushroomCow, Armadillo,
    // Camel, Hoglin, Sniffer, Goat and Frog: "EntityTypes.<its type>.create(level, EntitySpawnReason.BREEDING)" first.)
    if (!can_spawn(ageable ? mob.offspring : type) || ents_.full()) return Used::kPass;
    u32 slot;
    if (ageable) {
        slot = spawn_offspring(mob.offspring, x, y, z, offspring_of(row, row));
    } else {
        slot = summon(type, x, y, z, 0.0f);
        const u32 baby = ents_.by_slot(slot);
        if (mob.classes & mobs::kClassZombie)
            set_baby_zombie(baby, true);
        else
            set_baby_zoglin(baby, true);
    }
    // applyComponentsFromItemStack: what its class takes of the stack (over what getBreedOffspring drew), then
    // Entity's - the name and the custom data. No tag of the egg's is loaded here.
    take_stack_components(ents_.by_slot(slot), held, {});
    const item::Patches::Found name = item::effective(held, item::component::kCustomName);
    if (name.state == item::Patches::State::kSet && !name.value.empty()) {
        const u32 baby = ents_.by_slot(slot);
        ents_.make_cold(baby).name.assign(name.value.begin(), name.value.end());
        ents_.dirty[baby] |= 1u << ed::entity::kCustomName;
    }
    // "this.customData = value" (CustomData: a compound, kept as its type and payload; none where it is empty).
    const item::Patches::Found data = item::effective(held, item::component::kCustomData);
    if (data.state == item::Patches::State::kSet && data.value.size() > 2 && data.value[0] == nbt::kCompound)
        ents_.make_cold(ents_.by_slot(slot)).data.assign(data.value.begin(), data.value.end());
    consume(pi, hand);  // "spawnEggStack.consume(1, player)": a creative player keeps it
    // Mob.checkAndHandleImportantInteractions: "offspring.ifPresent(o -> onOffspringSpawnedFromEgg(player, o))" - of a
    // zombie (Zombie's: "offspring.setCanPickUpLoot(random.nextFloat() < 0.55f * difficultyModifier)", the parent's
    // draw, at the young one's block); Mob's does nothing. (The game event ENTITY_INTERACT: nothing listens.)
    if (mob.classes & mobs::kClassZombie) {
        const u32 baby = ents_.by_slot(slot);
        const BlockPos at{floor_int(x), floor_int(y), floor_int(z)};
        entity::Cold& c = ents_.make_cold(baby);
        const bool loot = random_float() < 0.55f * special_multiplier(at);
        c.bits = static_cast<u16>(loot ? c.bits | entity::cold::kPickUpLoot : c.bits & ~entity::cold::kPickUpLoot);
    }
    return Used::kSuccessServer;
}

// <Class>.applyImplicitComponents, of the ported classes that have one (Entity's - the name, the custom data - is the
// caller's): Cow, Pig and Chicken take "<kind>/variant" and "<kind>/sound_variant", MushroomCow
// "mooshroom/variant", Frog "frog/variant", Sheep "sheep/color" ("setColor": its wool stays shorn or not), Shulker
// "shulker/color" ("setVariant(Optional.of(color))"). `over`: the egg's own tag, which EntityType's stack config loads after the
// components (updateCustomEntityTag behind appendComponentsConfig), merged over what the mob saves - so what its
// reader makes of a key the egg's tag has wins: Cow's, Pig's, Chicken's "variant" and "sound_variant" where they name
// an entry of the registry ("ifPresent": one that is not leaves the component's); MushroomCow's "Type" whatever it
// says ("orElse(Variant.DEFAULT)": red); Sheep's "Color" whatever it holds (dye_or: white where it is no colour);
// Shulker's "Color" (getByteOr, read_entity_tag's). The sheep's colour is put on here, the tag's included:
// finalize_spawn, which vanilla runs before the tag, runs after it here and draws over a white one - it cannot tell
// a tag's white from none.
void Game::take_stack_components(u32 row, const ItemStack& stack, nbt::Tag over) {
    namespace co = item::component;
    const auto value = [&](u32 component, u32 bound) -> i32 {
        const item::Patches::Found f = item::effective(stack, component);
        if (f.state != item::Patches::State::kSet || f.value.empty()) return -1;
        Reader r(f.value);
        const u32 v = r.varint();  // (the id of a registry's entry, or of an enum's constant: held to `bound` when decoded)
        return r.ok && v < bound ? static_cast<i32>(v) : -1;
    };
    const entity::Cold* c = ents_.cold(row);
    u32 variant = co::kCount, sound = co::kCount, variants = 0, sounds = 0;
    switch (ents_.type[row]) {
        case entity_type::kCow:
            variant = co::kCowVariant, sound = co::kCowSoundVariant;
            variants = reg::cow_variant::kCount, sounds = reg::cow_sound_variant::kCount;
            break;
        case entity_type::kPig:
            variant = co::kPigVariant, sound = co::kPigSoundVariant;
            variants = reg::pig_variant::kCount, sounds = reg::pig_sound_variant::kCount;
            break;
        case entity_type::kChicken:
            variant = co::kChickenVariant, sound = co::kChickenSoundVariant;
            variants = reg::chicken_variant::kCount, sounds = reg::chicken_sound_variant::kCount;
            break;
        case entity_type::kMooshroom: variant = co::kMooshroomVariant, variants = std::size(entity::kMooshroomNames); break;
        case entity_type::kFrog: variant = co::kFrogVariant, variants = reg::frog_variant::kCount; break;
        case entity_type::kSheep: {
            i32 colour = value(co::kSheepColor, 16);
            if (over.get("Color")) colour = dye_or(over, "Color", 0);  // "input.read(...).orElse(DEFAULT_COLOR)"
            if (colour >= 0) set_wool(row, static_cast<u8>(((c ? c->wool : 0) & 16) | colour));
            return;
        }
        case entity_type::kShulker: {
            const i32 colour = value(co::kShulkerColor, 16);
            if (colour < 0 || over.get("Color")) return;
            ents_.make_cold(row).variant = static_cast<u8>(colour + 1);
            ents_.dirty[row] |= 1u << ed::shulker::kColor;
            return;
        }
        case entity_type::kGoat:  // (no component is a goat's - what an egg's tag says of it is put back over finalize_goat's)
            if (over.get("IsScreamingGoat")) set_goat(row, entity::goat::kScreaming, bool_or(over, "IsScreamingGoat", false));
            if (over.get("HasLeftHorn")) set_goat(row, entity::goat::kNoLeftHorn, !bool_or(over, "HasLeftHorn", true));
            if (over.get("HasRightHorn")) set_goat(row, entity::goat::kNoRightHorn, !bool_or(over, "HasRightHorn", true));
            return;
        default: return;
    }
    const entity::Variants vs = entity::variants_of(ents_.type[row]);
    const bool told = ents_.type[row] == entity_type::kMooshroom ? static_cast<bool>(over.get("Type"))
                                                                 : named_entry(over, "variant", vs.names, true) != 0;
    if (const i32 v = value(variant, variants); v >= 0 && !told) set_variant(row, static_cast<u32>(v));
    if (sound != co::kCount)
        if (const i32 v = value(sound, sounds); v >= 0 && !named_entry(over, "sound_variant", vs.sound_names, true))
            set_sound_variant(row, static_cast<u32>(v));
}

// DyeItem.interactLivingEntity: a sheep that has its wool takes the colour of the dye - one dye less - and it is
// heard by everybody but the player, whose client made the sound itself.
Game::Used Game::dye_sheep(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (ents_.type[row] != entity_type::kSheep || !alive(row)) return Used::kPass;
    const item::Patches::Found dye = item::effective(held, item::component::kDye);
    if (dye.state != item::Patches::State::kSet || dye.value.empty() || dye.value[0] > 15) return Used::kPass;
    const entity::Cold* c = ents_.cold(row);
    const u8 wool = c ? c->wool : 0;
    if ((wool & 16) || (wool & 15) == dye.value[0]) return Used::kPass;  // "sheep.isSheared()", "sheep.getColor() == dyeColor"
    entity_sound(ents_.slot[row], gen::sound::kItemDyeUse, cb::Sound::kSourcePlayers, 1.0f, 1.0f, pi);
    set_wool(row, static_cast<u8>((wool & 16) | dye.value[0]));
    consume(pi, hand);
    return Used::kSuccess;
}

}  // namespace server
