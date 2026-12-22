// SPDX-License-Identifier: GPL-3.0-or-later
// A bucket with somebody in it, and those who go into one: a cod, a salmon, a tropical fish, a pufferfish, a tadpole, an
// axolotl and a sulfur cube. Ports of (26.3):
//   MobBucketItem (use: BucketItem's; emptyContents, playEmptySound, checkExtraContent, spawn), and a dispenser's of it
//   Bucketable (bucketMobPickup, saveDefaultDataToBucketTag, loadDefaultDataFromBucketTag), and of each class its
//     saveToBucketTag, loadFromBucketTag, getPickupSound, canBePickedUpWithBucket, applyImplicitComponent
//   addAdditionalSaveData, readAdditionalSaveData, finalizeSpawn and getDefaultDimensions of the seven, as far as they are of
//   what
//     an animal of its kind looks like: an axolotl's and a tropical fish's variant, a salmon's size, how far a pufferfish is
//     blown up, a tadpole's age (entity::Cold::figure, entity/bucketed.hpp) - and that it was in a bucket (Cold::from_bucket)
//
// None of the seven has a mind here, so what comes out of a bucket is what /summon makes: a fish, a tadpole and a cube stay where
// they are put, an axolotl falls and is pushed. What is therefore not here: that they swim, flop, puff up, play dead, heal; that
// a tadpole grows into a frog (its age is kept as it is, and goes into the bucket and out of it); that being out of a bucket
// keeps one from being removed far from everybody (nothing here removes them). An axolotl's HuntingCooldown, which is its
// brain's, is lost in a bucket. That one of those that stand still has no gravity is not known of them (they all have the flag
// here): no bucket says so. A sulfur cube is of size one (gen_attributes.py), so a grown one comes out as small as a young one.
// Nor are here: statistics and advancements.
#include <cmath>

#include "base/log.hpp"
#include "entity/bucketed.hpp"
#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace cold = entity::cold;
namespace comp = item::component;
namespace mob_bucket = proto::gen::mob_bucket;
using State = item::Patches::State;

namespace {

const mob_bucket::Row* bucket_of_item(u32 item) {
    for (const mob_bucket::Row& row : mob_bucket::kRows)
        if (row.item == item) return &row;
    return nullptr;
}
const mob_bucket::Row* bucket_of_type(u32 type) {
    for (const mob_bucket::Row& row : mob_bucket::kRows)
        if (row.type == type) return &row;
    return nullptr;
}

// Bucketable.getPickupSound, of each.
u32 pickup_sound(u32 type) {
    switch (type) {
        case entity_type::kAxolotl: return gen::sound::kItemBucketFillAxolotl;
        case entity_type::kTadpole: return gen::sound::kItemBucketFillTadpole;
        case entity_type::kSulfurCube: return gen::sound::kItemBucketFillSulfurCube;
        default: return gen::sound::kItemBucketFillFish;
    }
}

// A tag's boolean, where it has one (CompoundTag.getBoolean: any number, by its byte).
bool says(nbt::Tag tag, std::string_view key, bool& on) {
    const nbt::Tag t = tag.get(key);
    if (!t.numeric()) return false;
    on = t.byte_value() != 0;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------- what each is one of

i32 Game::figure(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    return java_add(c ? c->figure : 0, entity::bucketed_of(ents_.type[row]).standard);
}
void Game::set_figure(u32 row, i32 figure) {
    const entity::Bucketed of = entity::bucketed_of(ents_.type[row]);
    const i32 off = java_sub(figure, of.standard);
    if (const entity::Cold* had = ents_.cold(row); (had ? had->figure : 0) == off) return;
    ents_.make_cold(row).figure = off;
    if (of.figure != entity::kNoData) ents_.dirty[row] |= 1u << of.figure;
}

// Bucketable.setFromBucket. (Tadpole's does nothing.)
void Game::set_from_bucket(u32 row) {
    const entity::Bucketed of = entity::bucketed_of(ents_.type[row]);
    if (of.from_bucket == entity::kNoData) return;
    ents_.make_cold(row).from_bucket = true;
    ents_.dirty[row] |= 1u << of.from_bucket;
}

// The finalizeSpawn of the class, of one that comes by itself: Axolotl's and Salmon's before Mob's, TropicalFish's `behind` it.
// (An axolotl's "getVariant" is one of two that were drawn for its group: of one alone, one of the two. Its variants but the blue
// one.)
void Game::finalize_bucketed(u32 row, bool behind) {
    switch (ents_.type[row]) {
        case entity_type::kAxolotl: {
            if (behind) return;
            const u32 pair[2] = {random_int(4), random_int(4)};  // Axolotl.Variant.getCommonSpawnVariant
            return set_figure(row, static_cast<i32>(pair[random_int(2)]));
        }
        case entity_type::kSalmon:
            if (!behind) set_figure(row, entity::salmon_drawn(random_int(95)));
            return;
        case entity_type::kTropicalFish:
            if (behind)
                set_figure(row, entity::tropical_fish_drawn([this] { return random_float(); },
                                                            [this](u32 bound) { return random_int(bound); }));
            return;
        default: return;
    }
}

// applyImplicitComponents of the seven: what a stack - an egg, a bucket - says its mob is.
void Game::take_bucketed_components(u32 row, const ItemStack& stack) {
    const auto value = [&](u32 component, i32 otherwise) -> i32 {  // (an enum's id: held to its constants when it was decoded)
        const item::Patches::Found f = item::effective(stack, component);
        if (f.state != State::kSet || f.value.empty()) return otherwise;
        Reader r(f.value);
        const u32 v = r.varint();
        return r.ok ? static_cast<i32>(v) : otherwise;
    };
    switch (ents_.type[row]) {
        case entity_type::kAxolotl:
            if (const i32 v = value(comp::kAxolotlVariant, -1); v >= 0 && v < 5) set_figure(row, v);
            return;
        case entity_type::kSalmon:
            if (const i32 v = value(comp::kSalmonSize, -1); v >= 0 && v < 3) set_figure(row, v);
            return;
        case entity_type::kTropicalFish: {
            const u32 is = static_cast<u32>(figure(row));
            set_figure(row, entity::real_tropical_fish(entity::pack_tropical_fish(
                                static_cast<u32>(value(comp::kTropicalFishPattern, static_cast<i32>(is & 0xFFFF))),
                                static_cast<u32>(value(comp::kTropicalFishBaseColor, static_cast<i32>((is >> 16) & 0xFF))),
                                static_cast<u32>(value(comp::kTropicalFishPatternColor, static_cast<i32>(is >> 24))))));
            return;
        }
        case entity_type::kSulfurCube: {  // setSulfurCubeContent: "setItemSlotAndDropWhenKilled(BODY, ...create())"
            const item::Patches::Found f = item::effective(stack, comp::kSulfurCubeContent);
            if (f.state != State::kSet) return;
            std::vector<item::Contained> held;
            item::contained(comp::kSulfurCubeContent, f.value, held);
            if (held.empty()) return;
            ItemStack block = item::stack_of(held[0]);
            if (block.empty()) return;
            set_mob_item(row, item::equip::kBody, std::move(block));
            ents_.make_cold(row).drop_chance[item::equip::kBody] = 2.0f;  // DropChances.PRESERVE_ITEM_DROP_CHANCE
            return;
        }
        default: return;
    }
}

// Mob.playAmbientSound of those of them that say anything (Axolotl.getAmbientSound: "isInWater() ? AXOLOTL_IDLE_WATER :
// AXOLOTL_IDLE_AIR" - one that has just been made has not looked yet, and is in none).
void Game::play_bucketed_ambient(u32 row) {
    switch (ents_.type[row]) {
        case entity_type::kCod: return make_sound(row, gen::sound::kEntityCodAmbient);
        case entity_type::kSalmon: return make_sound(row, gen::sound::kEntitySalmonAmbient);
        case entity_type::kTropicalFish: return make_sound(row, gen::sound::kEntityTropicalFishAmbient);
        case entity_type::kAxolotl: return make_sound(row, gen::sound::kEntityAxolotlIdleAir);
        default: return;
    }
}

// ---------------------------------------------------------------------------- their tags

// readAdditionalSaveData of the seven, of what is no other mob's.
void Game::read_bucketed_tag(u32 type, nbt::Tag tag, entity::Cold& c) {
    const entity::Bucketed of = entity::bucketed_of(type);
    if (!of.is_one) return;
    if (of.from_bucket != entity::kNoData)
        c.from_bucket = bool_or(tag, type == entity_type::kSulfurCube ? "from_bucket" : "FromBucket", false);
    switch (type) {
        case entity_type::kAxolotl: {  // Axolotl.Variant.LEGACY_CODEC: an int, and one that is none of the five is the first
            const i32 v = int_or(tag, "Variant", 0);
            c.figure = v >= 0 && v < 5 ? v : 0;
            return;
        }
        case entity_type::kSalmon: {  // "type": Salmon.Variant.CODEC, a name - or DEFAULT
            const u8 named = named_entry(tag, "type", entity::kSalmonNames, false);
            c.figure = named ? named - 1 - of.standard : 0;
            return;
        }
        case entity_type::kTropicalFish: c.figure = entity::real_tropical_fish(int_or(tag, "Variant", 0)); return;
        case entity_type::kPufferfish: c.figure = std::min(int_or(tag, "PuffState", 0), 2); return;  // (below nought too)
        case entity_type::kTadpole:
            c.figure = int_or(tag, "Age", 0);
            if (bool_or(tag, "AgeLocked", false)) c.bits |= cold::kAgeLocked;
            return;
        default: return;
    }
}

// ...once it is on the entity: whoever sees it is told.
void Game::bucketed_loaded(u32 row) {
    const entity::Bucketed of = entity::bucketed_of(ents_.type[row]);
    const entity::Cold* c = ents_.cold(row);
    if (LIKELY(!of.is_one) || !c) return;
    if (c->figure && of.figure != entity::kNoData) ents_.dirty[row] |= 1u << of.figure;
    if (c->from_bucket && of.from_bucket != entity::kNoData) ents_.dirty[row] |= 1u << of.from_bucket;
    if (ents_.type[row] == entity_type::kTadpole && (c->bits & cold::kAgeLocked))
        ents_.dirty[row] |= 1u << ed::tadpole::kAgeLocked;
}

// addAdditionalSaveData. `all`: every key, as `/data get` shows them; else what a chunk's bytes need.
void Game::write_bucketed_tag(u32 row, nbt::Writer& w, bool all) const {
    const u32 type = ents_.type[row];
    const entity::Bucketed of = entity::bucketed_of(type);
    if (LIKELY(!of.is_one)) return;
    const entity::Cold* c = ents_.cold(row);
    if (const bool from = c && c->from_bucket;
        from || (all && of.from_bucket != entity::kNoData) || (all && type == entity_type::kTadpole))
        w.put_byte(type == entity_type::kSulfurCube ? "from_bucket" : "FromBucket", from || type == entity_type::kTadpole);
    if (all && type == entity_type::kTadpole)
        w.put_byte("AgeLocked", c && (c->bits & cold::kAgeLocked));  // (else write_cold_tag's)
    if (!all && !(c && c->figure)) return;
    const i32 is = figure(row);
    switch (type) {
        case entity_type::kAxolotl:
        case entity_type::kTropicalFish: w.put_int("Variant", is); return;
        case entity_type::kSalmon: w.put_string("type", entity::kSalmonNames[std::clamp(is, 0, 2)]); return;
        case entity_type::kPufferfish: w.put_int("PuffState", is); return;
        case entity_type::kTadpole: w.put_int("Age", is); return;
        default: return;
    }
}

// ---------------------------------------------------------------------------- out of a bucket

// MobBucketItem's BucketItem.use, by a hand: its water where the holder looks - of a sulfur cube's, which holds none, nothing but
// the sound - and then who is in it.
Game::Used Game::use_mob_bucket(u32 pi, const ItemStack& held, u32 hand) {
    const mob_bucket::Row* const bucket = bucket_of_item(held.item());
    const world::ClipHit hit = pov_hit(pi, world::ClipFluid::kNone);  // MobBucketItem.getFluidContext
    if (!bucket || !hit.hit) return Used::kPass;
    // (What the stack says of the mob is kept with it: a heavy one waits.)
    if (!may_use(pi, held)) return Used::kPass;
    const BlockPos pos{hit.x, hit.y, hit.z};
    const BlockPos beside{hit.x + world::kStepX[hit.face], hit.y + world::kStepY[hit.face], hit.z + world::kStepZ[hit.face]};
    const u32 facts = world::state::kFluidFacts[world_.block(pos.x, pos.y, pos.z)];
    const BlockPos into = bucket->water && (facts & world::state::kFluidContainer) ? pos : beside;
    if (bucket->water) {
        if (!empty_bucket(pi, world::fluid::kWater, into, &hit, bucket->empty_sound)) return Used::kPass;
    } else {
        play_sound(bucket->empty_sound, cb::Sound::kSourceNeutral, into.x + 0.5, into.y + 0.5, into.z + 0.5, 1.0f, 1.0f, pi);
    }
    // (At `into`, wherever the water went. Where there is no room for anybody nobody is lost: the bucket stays as it is, and its
    // holder's client, which has emptied it, is shown it again.)
    if (!let_out_of_bucket(pi, held, into)) {
        owe_menu(pi);
        return Used::kSuccess;
    }
    if (!players_[pi].instabuild()) filled_result(pi, hand, ItemStack(gen::item::kBucket, 1));
    return Used::kSuccess;
}

// ...by a dispenser, into the block before it. kDroppedTwice: the water went nowhere, and the bucket is as it was. (kFailed: it
// is too heavy for now, or there is no room for anybody.)
Game::Dispensed Game::dispense_mob_bucket(BlockPos front, const ItemStack& stack) {
    const mob_bucket::Row* const bucket = bucket_of_item(stack.item());
    if (!bucket || !dispenser_may_use(stack)) return Dispensed::kFailed;
    if (bucket->water) {
        if (!empty_bucket(kNone, world::fluid::kWater, front, nullptr, bucket->empty_sound)) return Dispensed::kDroppedTwice;
    } else {
        play_sound(bucket->empty_sound, cb::Sound::kSourceNeutral, front.x + 0.5, front.y + 0.5, front.z + 0.5, 1.0f, 1.0f);
    }
    return let_out_of_bucket(kNone, stack, front) ? Dispensed::kDone : Dispensed::kFailed;
}

// MobBucketItem.checkExtraContent, spawn: made as an egg makes it (EntityType.create with createDefaultStackConfig: its
// finalizeSpawn, what the stack's components are of, the stack's own entity tag if it is of this type), then loaded with what
// the bucket kept of it, and heard. False: there is no room for another entity. (Asked here, behind the water: what that broke
// has dropped by now.)
bool Game::let_out_of_bucket(u32 pi, const ItemStack& stack, BlockPos at) {
    const u32 type = bucket_of_item(stack.item())->type;
    if (ents_.full()) return false;
    if (can_spawn(type)) {  // (else "mob == null": in peace, of what is no peaceful one's)
        const double y = place_to_hatch(type, at, false);
        const float yaw = wrap_degrees(random_float() * 360.0f);
        const u32 slot = summon(type, static_cast<double>(at.x) + 0.5, y, static_cast<double>(at.z) + 0.5, yaw);
        finalize_spawn(slot, nullptr, SpawnReason::kBucket);
        take_stack_components(ents_.by_slot(slot), stack);
        if (const EggType own = egg_type(stack); own.ok && own.type == type) {  // DataComponents.ENTITY_DATA
            nbt::Doc doc;
            std::string why;
            if (doc.parse(own.rest, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
                doc.root().type == nbt::kCompound && !load_over(slot, doc.root(), why))
                LOG_DEBUG("a bucket whose tag asks for what this server cannot make: %s", why.c_str());  // (it is as it was)
        }
        const u32 row = ents_.by_slot(slot);
        nbt::Doc kept;
        nbt::Tag tag;
        if (const item::Patches::Found f = item::effective(stack, comp::kBucketEntityData);
            f.state == State::kSet && kept.parse(f.value, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            tag = kept.root();
        load_from_bucket(row, tag);
        set_from_bucket(row);
        play_bucketed_ambient(row);
        wake(slot);
    }
    game_event(events::kEntityPlace, at, pi);
    return true;
}

// Bucketable.loadDefaultDataFromBucketTag, then what the class has of its own: each key where the bucket has it. (Of NoGravity
// what says yes; no: one that has just been made has it from nobody.)
void Game::load_from_bucket(u32 row, nbt::Tag tag) {
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    bool on = false;
    const auto bit = [&](u16 which) {
        entity::Cold& c = ents_.make_cold(row);
        c.bits = static_cast<u16>(on ? c.bits | which : c.bits & ~which);
    };
    if (says(tag, "NoAI", on)) bit(cold::kNoAi), ents_.dirty[row] |= 1u << ed::mob::kMobFlags;
    if (says(tag, "Silent", on)) bit(cold::kSilent), ents_.dirty[row] |= 1u << ed::entity::kSilent;
    if (says(tag, "NoGravity", on) && on) take_gravity(slot);
    if (says(tag, "Glowing", on)) bit(cold::kGlowing), ents_.set_shared_flag(row, entity::shared_flag::kGlowing, on);
    if (says(tag, "Invulnerable", on)) bit(cold::kInvulnerable);
    if (says(tag, "PersistenceRequired", on) && on) bit(cold::kPersistent);
    if (const nbt::Tag health = tag.get("Health"); health.numeric() && !std::isnan(health.as_float()))
        set_health(row, health.as_float());
    const bool cube = type == entity_type::kSulfurCube;
    if (cube || type == entity_type::kAxolotl) {
        // "setAge(tag.getIntOr("Age", 0)); setAgeLocked(tag.getBooleanOr("AgeLocked", 0))" - of a cube in small letters. (Whether
        // it is locked first: by that its age counts or does not.)
        on = bool_or(tag, cube ? "age_locked" : "AgeLocked", false);
        if (const entity::Cold* c = ents_.cold(row); on != (c && (c->bits & cold::kAgeLocked)))
            bit(cold::kAgeLocked), ents_.dirty[row] |= 1u << ed::ageable_mob::kAgeLocked;
        const i32 age = int_or(tag, cube ? "age" : "Age", 0);
        if (age != 0 || age_of(row) != 0) set_age(row, age, true);
    } else if (type == entity_type::kTadpole) {
        if (tag.get("Age").numeric()) set_figure(row, int_or(tag, "Age", 0));
        on = bool_or(tag, "AgeLocked", false);
        if (const entity::Cold* c = ents_.cold(row); on != (c && (c->bits & cold::kAgeLocked)))
            bit(cold::kAgeLocked), ents_.dirty[row] |= 1u << ed::tadpole::kAgeLocked;
    }
}

// ---------------------------------------------------------------------------- into a bucket

// Bucketable.bucketMobPickup: a bucket of water - of a sulfur cube an empty one, and none takes a young cube
// (SulfurCube.mobInteract asks a baby for food alone) - takes up one that is alive, heard as it does, with what it is and has.
// The player holds it then, or - a creative one, whose hand keeps its bucket - has it besides.
Game::Used Game::take_into_bucket(u32 pi, u32 row, u32 hand, const ItemStack& held) {
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    const bool cube = type == entity_type::kSulfurCube;
    if (held.item() != (cube ? gen::item::kBucket : gen::item::kWaterBucket)) return Used::kPass;
    if (const entity::Cold* c = ents_.cold(row); cube && c && is_small(row, *c)) return Used::kPass;
    // What it has is copied into the stack, which is its holder's to pay for; and it may be more than a stack may hold. Then it
    // stays where it is - and its holder's client, which has taken it up already (Bucketable.bucketMobPickup runs there too), is
    // shown its hand and the mob again.
    ItemStack full(bucket_of_type(type)->item, 1);
    const entity::Cold* const told = ents_.cold(row);
    const u64 bytes = (told ? told->name.size() : 0) + (cube ? item::patch_bytes(equipment(row, item::equip::kBody)) : 0);
    if (UNLIKELY(!admit_copy(players_[pi], bytes) || !save_to_bucket(row, full))) {
        owe_menu(pi);
        prepare_tracker();
        tracker_.show_again(pi, row, out(pi));
        return Used::kFail;
    }
    mob_play_sound(row, pickup_sound(type), 1.0f, 1.0f);
    game_event_of(events::kEntityInteract, row, pi);  // (Mob.interact's, of one that is gone by then: now)
    let_go(slot, true);                               // "if (pickupEntity instanceof Leashable leashable) leashable.dropLeash()"
    remove_entity(slot);
    filled_result(pi, hand, std::move(full), false);
    return Used::kSuccess;
}

// Bucketable.saveDefaultDataToBucketTag and the class's saveToBucketTag: its name, BUCKET_ENTITY_DATA, and what its class has a
// component for. False: it is more than a stack may hold.
bool Game::save_to_bucket(u32 row, ItemStack& bucket) const {
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    const entity::Cold none{};
    const entity::Cold* const told = ents_.cold(row);
    const entity::Cold& c = told ? *told : none;
    item::PatchBuilder patch(bucket.patch());
    if (!c.name.empty()) patch.set(comp::kCustomName, c.name);
    base::ByteBuf built, data;
    nbt::Writer w(built);
    w.root(nbt::kCompound);
    if (c.bits & cold::kNoAi) w.put_byte("NoAI", 1);
    if (c.bits & cold::kSilent) w.put_byte("Silent", 1);
    // (What stands still because nothing here moves it has the flag too: save_entity.)
    const bool moves = slot < movers_.size() && movers_[slot].kind != proto::gen::physics::kMoverNone;
    if (moves && (ents_.flags[row] & entity::flag::kNoGravity)) w.put_byte("NoGravity", 1);
    if (c.bits & cold::kGlowing) w.put_byte("Glowing", 1);
    if (c.bits & cold::kInvulnerable) w.put_byte("Invulnerable", 1);
    if (c.bits & cold::kPersistent) w.put_byte("PersistenceRequired", 1);
    w.put_float("Health", health(row));
    const bool locked = (c.bits & cold::kAgeLocked) != 0;
    if (type == entity_type::kAxolotl) w.put_int("Age", age_of(row)), w.put_byte("AgeLocked", locked);
    if (type == entity_type::kTadpole) w.put_int("Age", figure(row)), w.put_byte("AgeLocked", locked);
    if (type == entity_type::kSulfurCube) w.put_int("age", age_of(row)), w.put_byte("age_locked", locked);
    w.end_compound();
    // As a stack has it: read as anybody's value is, which puts its entries in the order vanilla's have.
    if (item::check_value(comp::kBucketEntityData, {built.data, built.len}, data) != item::Verdict::kOk) return false;
    patch.set(comp::kBucketEntityData, {data.data, data.len});
    const auto id = [&](u32 component, u32 value) {
        u8 bytes[8];  // (put_varint stores eight bytes, whatever the number's length)
        patch.set(component, {bytes, static_cast<usize>(put_varint(bytes, value) - bytes)});
    };
    const u32 is = static_cast<u32>(figure(row));
    if (type == entity_type::kAxolotl) id(comp::kAxolotlVariant, is);
    if (type == entity_type::kSalmon) id(comp::kSalmonSize, is);
    if (type == entity_type::kTropicalFish) {
        id(comp::kTropicalFishPattern, is & 0xFFFF);
        id(comp::kTropicalFishBaseColor, (is >> 16) & 0xFF);
        id(comp::kTropicalFishPatternColor, is >> 24);
    }
    base::ByteBuf block;
    if (const ItemStack& held = equipment(row, item::equip::kBody); type == entity_type::kSulfurCube && !held.empty()) {
        item::put_template(block, held);
        patch.set(comp::kSulfurCubeContent, {block.data, block.len});
    }
    item::PatchId made = 0;
    if (patch.build(made) != item::Verdict::kOk) return false;
    bucket = ItemStack(bucket.item(), bucket.count(), item::sanitized(bucket.item(), made));
    return true;
}

}  // namespace server
