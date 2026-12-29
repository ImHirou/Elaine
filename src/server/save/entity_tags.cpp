// SPDX-License-Identifier: GPL-3.0-or-later
// An entity out of a tag: `/summon pig ~ ~ ~ {CustomName:"Bob",NoAI:1b}`, what a chunk kept
// of an entity, and a spawn egg's tag over the mob it has made. The keys are those of Entity.load and of
// readAdditionalSaveData of LivingEntity, Mob, AgeableMob, ItemEntity, PrimedTnt,
// FallingBlockEntity, ArmorStand, Projectile, ThrowableItemProjectile and AbstractArrow (26.3), and of the classes below
// them (a pig's variant).
//
// What a tag says that every entity has a place for goes there - its motion into the table,
// its fuse into the fuse. The rest - a name, tags, whether it is heard, an armor stand's pose -
// is cold (entity::Cold): few entities have any, and it is read when one is shown or saved.
//
// A tag is read whole before anything is made of it: what this server cannot do - a small armor stand or a marker; a text
// it does not read - is refused in words of our own, and no entity appears.
#include <algorithm>
#include <cmath>

#include "base/each_once.hpp"
#include "base/log.hpp"
#include "entity/variants.hpp"
#include "item/ammo.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/items/predicates.hpp"
#include "server/locator.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/equipment.hpp"
#include "server/records/teams.hpp"
#include "server/save/tag_values.hpp"
#include "text/component.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace cold = entity::cold;
namespace equip = item::equip;

// BuiltInRegistries.SOUND_EVENT.byNameCodec(): the event of a name - a server's memory of what a crossbow's arrow sounds
// like, or a command's; `otherwise` for a name that is none ("orElse(getDefaultHitGroundSoundEvent())").
u32 sound_event_id(std::string name, u32 otherwise) {
    if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
    const auto& names = proto::gen::static_registry::kSoundEventNames;
    const auto it = std::find(std::begin(names), std::end(names), name);
    return it == std::end(names) ? otherwise : static_cast<u32>(it - std::begin(names));
}

u32 entity_type_of(nbt::Tag id) {
    proto::Identifier name;
    if (id.type != nbt::kString || !proto::parse_identifier(id.str(), name)) return world::kNoId;
    return world::find_entity_type(std::string(name.ns) + ":" + std::string(name.path));
}

// BlockState.CODEC (26.3: "Codec.either(BLOCK.byNameCodec(), FULL_CODEC)"): the block's name alone - its default
// state -, or {id, properties} (StateHolder.codec: a dispatch on "id", then lenientOptionalFieldOf("properties") - a
// property that is not named, or named wrongly, is the default state's). Not the {Name, Properties} of a chunk's palette.
bool block_state_of(nbt::Tag state, world::BlockState& out, std::string_view id_key, std::string_view properties_key) {
    const nbt::Tag name = state.type == nbt::kCompound ? state.get(id_key) : state;
    if (name.type != nbt::kString) return false;
    std::string id = nbt::to_utf8(name.str());
    if (id.find(':') == std::string::npos) id.insert(0, "minecraft:");
    const u32 block = world::find_block(id);
    if (block == world::kNoId) return false;
    const world::BlockInfo& bi = world::block_info(block);
    world::BlockState s = bi.default_state;
    if (const nbt::Tag given = state.get(properties_key); given.type == nbt::kCompound) {
        for (u32 i = 0, n = world::block_property_count(block); i < n; ++i) {
            const world::BlockProperty p = world::block_property(block, i);
            const nbt::Tag value = given.get(p.name);
            if (value.type != nbt::kString) continue;
            const auto it = std::find(p.values.begin(), p.values.end(), value.str());
            if (it == p.values.end()) continue;
            const i32 now = static_cast<i32>((s - bi.first_state) / p.stride % p.values.size());
            s = static_cast<world::BlockState>(s + (static_cast<i32>(it - p.values.begin()) - now) * static_cast<i32>(p.stride));
        }
    }
    out = s;
    return true;
}

// UUIDUtil.CODEC: four ints, the most significant first.
bool uuid_of(nbt::Tag tag, Uuid& out) {
    i32 parts[4];
    if (!ints_of(tag, parts)) return false;
    out = {static_cast<u64>(static_cast<u32>(parts[0])) << 32 | static_cast<u32>(parts[1]),
           static_cast<u64>(static_cast<u32>(parts[2])) << 32 | static_cast<u32>(parts[3])};
    return true;
}
bool read_uuids(nbt::Tag t, std::vector<Uuid>& out) {
    out.clear();
    if (!t) return true;
    if (!t.collection()) return false;
    for (const nbt::Tag e : t.elements()) {
        Uuid u;
        if (!e.collection() || e.size() != 4 || !uuid_of(e, u)) return out.clear(), false;
        out.push_back(u);
    }
    base::each_once(out, [](const Uuid& a, const Uuid& b) { return a.hi != b.hi ? a.hi < b.hi : a.lo < b.lo; });
    return true;
}

namespace {

using equipment::kSlotNames;  // EquipmentSlot.getName, by ordinal
// ArmorStand.ArmorStandPose.CODEC's fields, in the order of the six rotations a client is sent.
constexpr std::string_view kPoseNames[6] = {"Head", "Body", "LeftArm", "RightArm", "LeftLeg", "RightLeg"};

// ArmorStand.DEFAULT_*_POSE, in that order.
constexpr float kDefaultPose[6][3] = {{0, 0, 0}, {0, 0, 0}, {-10, 0, -10}, {-15, 0, 10}, {-1, 0, -1}, {1, 0, 1}};

bool flag(nbt::Tag tag, std::string_view name) { return bool_or(tag, name, false); }  // getBooleanOr(name, false)
// getIntOr - and, its low bits, getShortOr and getByteOr.
i32 number(nbt::Tag tag, std::string_view name, i32 fallback) { return int_or(tag, name, fallback); }

// NeutralMob.readPersistentAngerSaveData, of an enderman, a zombified piglin, a polar bear and an iron golem: "anger_end_time" -
// else the old "AngerTime" -, "angry_at".
template <class Tag>
void read_anger(nbt::Tag tag, Tag& out) {
    if (const nbt::Tag end = tag.get("anger_end_time"); end.numeric())
        out.anger_end = end.long_value(), out.has_anger_end = true;
    else if (const nbt::Tag time = tag.get("AngerTime"); time.numeric())
        out.anger_time = time.int_value(), out.has_anger_time = true;
    out.has_angry_at = uuid_of(tag.get("angry_at"), out.angry_at);
}

// What the hooks of its classes read of a tag (ClassHooks::loading, loaded), kept until its entity is made:
// the keys their entries name (tools/mcgen/mobs/<family>.py: "saves").
void keep_saved(u32 type, nbt::Tag tag, std::vector<u8>& out) {
    const u8 mob = mobs::kMobOf[type];
    if (mob == mobs::kNoMob || mobs::kSavedKeysOf[mob].count == 0) return;
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    const mobs::SavedKeys& of = mobs::kSavedKeysOf[mob];
    for (u32 i = of.first; i < of.first + of.count; ++i)
        if (const nbt::Tag t = tag.get(mobs::kSavedKey[i])) w.put_raw(mobs::kSavedKey[i], t.type, t.bytes());
    w.end_compound();
    out.assign(kept.data, kept.data + kept.len);
}

}  // namespace

// ClassHooks::write, of a mob whose classes have it.
void Game::write_own_tag(u32 row, nbt::Writer& w, bool all) const {
    const ClassHooks& own_code = hooks_of(ents_.type[row]);
    if (LIKELY(own_code.write == nullptr && own_code.neutral == nullptr)) return;
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m) return;
    if (own_code.write) own_code.write(*this, row, *m, w, all);
    if (own_code.neutral) write_anger_tag(*m, w, all);
}

// Everything a tag can say of an entity of `type`, read: false and `why` where it asks for what
// this server cannot do.
bool Game::read_entity_tag(u32 type, nbt::Tag tag, EntityTag& out, std::string& why) {
    const entity_type::Info& info = entity_type::kInfo[type];
    if (tag.type != nbt::kCompound) return true;
    entity::Cold& c = out.cold;
    keep_saved(type, tag, out.own_keys);
    // ---- Entity.load
    double v[3];
    // (More than ten blocks a tick is none; and "setDeltaMovement" takes nothing of three one of which is no number.)
    if (doubles_of(tag.get("Motion"), v) && !std::isnan(v[0]) && !std::isnan(v[1]) && !std::isnan(v[2])) {
        for (u32 i = 0; i < 3; ++i) out.motion[i] = std::fabs(v[i]) <= 10.0 ? v[i] : 0.0;
        out.has_motion = true;
    }
    // "read("Rotation", Vec2.CODEC).orElse(Vec2.ZERO)" - and neither setYRot nor setXRot takes a float that is not finite
    // ("logAndPauseIfInIde(..); return"): that way the entity stays turned as it was, the other way as the tag says.
    if (const nbt::Tag turned = tag.get("Rotation")) {
        if (!doubles_of(turned, {v, 2})) v[0] = v[1] = 0.0;
        out.yaw = static_cast<float>(v[0]), out.pitch = static_cast<float>(v[1]);
        out.has_yaw = std::isfinite(out.yaw), out.has_pitch = std::isfinite(out.pitch);
    }
    if (const nbt::Tag t = tag.get("fall_distance"); t.numeric()) out.fall_distance = t.as_double();
    out.on_ground = flag(tag, "OnGround");
    out.no_gravity = flag(tag, "NoGravity");
    out.glowing = flag(tag, "Glowing");
    if (out.glowing) c.bits |= cold::kGlowing;  // Entity.hasGlowingTag: what an effect leaves alone when it ends
    c.fire = static_cast<i16>(number(tag, "Fire", 0));
    // "getIntOr("Air", getMaxAirSupply())": any int - but for as much as its kind holds, which is not kept as its own
    if (const i32 full = entity::Store::max_air_of(type), air = number(tag, "Air", full); air != full) c.air = air;
    c.portal_cooldown = number(tag, "PortalCooldown", 0);
    c.safe_until = std::max(number(tag, "invulnerable_time", 0), 0);  // (counted from its first tick here)
    c.ticks_frozen = number(tag, "TicksFrozen", 0);
    if (flag(tag, "Invulnerable")) c.bits |= cold::kInvulnerable;
    if (flag(tag, "CustomNameVisible")) c.bits |= cold::kNameVisible;
    if (flag(tag, "Silent")) c.bits |= cold::kSilent;
    if (const nbt::Tag name = tag.get("CustomName")) {
        base::ByteBuf text;
        const text::Result r = text::transcode(name, text);
        if (r == text::Result::kUnsupported) {
            why = "Names with parts of a text this server does not read";
            return false;
        }
        if (r == text::Result::kOk) c.name.assign(text.data, text.data + text.len);
    }
    if (const nbt::Tag tags = tag.get("Tags"); tags.type == nbt::kList && tags.size() <= 1024) {  // TAG_LIST_CODEC
        bool strings = true;
        for (const nbt::Tag t : tags.elements()) strings &= t.type == nbt::kString;
        if (strings) {
            for (const nbt::Tag t : tags.elements()) c.tags.push_back(nbt::to_utf8(t.str()));
            base::each_once(c.tags);  // ("this.tags" is a set)
        }
    }
    if (const nbt::Tag team = tag.get("Team"); team.type == nbt::kString) out.team = nbt::to_utf8(team.str());
    if (const nbt::Tag data = tag.get("data"); data.type == nbt::kCompound && data.size()) {  // CustomData.CODEC
        c.data.push_back(nbt::kCompound);
        c.data.insert(c.data.end(), data.bytes().begin(), data.bytes().end());
    }
    out.has_uuid = uuid_of(tag.get("UUID"), out.uuid);         // (whether the entity takes it, its maker says: Game::summon)
    if (entity::is_boat(type)) read_boat_tag(type, tag, out);  // (each in its own file: docs/conventions/riding.md)
    if (entity::is_cart(type)) read_cart_tag(type, tag, out);
    if (entity::is_horse(type)) read_horse_tag(type, tag, out);
    if (entity::is_tamable(type)) read_tame_tag(tag, c);  // (server/mobs/tame.cpp)
    if (out.horse.unread) {
        why = "Items with components this server does not read";
        return false;
    }
    // ---- LivingEntity, Mob, AgeableMob
    if (info.living) {
        // LivingEntity.readAdditionalSaveData: its attributes, then its health - which is held to
        // what the attributes say it may have, when the tag is put on the entity.
        read_attributes_tag(tag.get("attributes"), out.attributes);
        u32 weight = 0;
        for (const TagAttribute& a : out.attributes) {
            if (attribute_refused(a.attribute, a.base, false, why)) return false;
            if (a.attribute == entity::attr::kScale && !a.modifiers.empty()) {
                why = "Entities of another size";
                return false;
            }
            for (const entity::Modifier& m : a.modifiers) weight += static_cast<u32>(m.id().size()) + 24;
        }
        if (weight > kMaxModifierBytes) {
            why = "Entities with that many attribute modifiers";
            return false;
        }
        // "internalSetAbsorptionAmount(input.getFloatOr("AbsorptionAmount", 0.0f))", then the effects it has.
        if (const nbt::Tag absorbed = tag.get("AbsorptionAmount"); absorbed.numeric()) c.absorption = absorbed.as_float();
        read_effects_tag(tag.get("active_effects"), out.effects);
        Locator::read_icon(tag.get("locator_bar_icon"), out.icon);
        // "input.read("sleeping_pos", BlockPos.CODEC).ifPresentOrElse(.., this::clearSleepingPos)": it lies there from its first
        // tick on. (One so far off that no packet could say it is no bed's place: vanilla has it up again a tick later.)
        if (i32 bed[3]; three_ints(tag.get("sleeping_pos"), bed))
            if (const u64 at = pack_block_pos(bed[0], bed[1], bed[2]); unpack_block_pos(at) == BlockPos{bed[0], bed[1], bed[2]})
                c.bits |= cold::kSleeping, c.sleeping_pos = at;
        // "lastHurtByMob = EntityReference.read(input, "last_hurt_by_mob"); lastHurtByMobTimestamp = tickCount -
        // input.getIntOr("ticks_since_last_hurt_by_mob", 0)": who hurt it, by its UUID (four ints), and how long ago.
        out.has_hurt_by = uuid_of(tag.get("last_hurt_by_mob"), out.hurt_by);
        out.hurt_by_ticks = number(tag, "ticks_since_last_hurt_by_mob", 0);
        // "lastHurtByPlayer = EntityReference.read(input, "last_hurt_by_player"); lastHurtByPlayerMemoryTime =
        // input.getIntOr("last_hurt_by_player_memory_time", 0)". (Below nought is over, as nought is.)
        out.hurt_by_player.some = uuid_of(tag.get("last_hurt_by_player"), out.hurt_by_player.id);
        out.hurt_by_player_time = std::max(number(tag, "last_hurt_by_player_memory_time", 0), 0);
        out.hurt_time = short_or(tag, "HurtTime", 0), out.death_time = short_or(tag, "DeathTime", 0);
        if (const nbt::Tag health = tag.get("Health"); health.numeric()) {
            out.health = health.as_float();
            out.has_health = true;
        }
        if (const nbt::Tag worn = tag.get("equipment"); worn.type == nbt::kCompound) {  // EntityEquipment.CODEC
            for (u32 slot = 0; slot < equip::kCount; ++slot) {
                const nbt::Tag stack = worn.get(kSlotNames[slot]);
                if (!stack) continue;
                const item::Verdict r = item::stack_from_nbt(stack, c.worn[slot], true);
                if (r == item::Verdict::kUnsupported) {
                    why = "Items with components this server does not read";
                    return false;
                }
            }
        }
    }
    if (info.mob || entity::is_boat(type)) {
        // Mob's, AbstractBoat's "readLeashData(input)": Leashable.LeashData.CODEC is "Codec.xor(UUIDUtil.CODEC.fieldOf("UUID")
        // .codec(), BlockPos.CODEC)".
        const nbt::Tag leash = tag.get("leash");
        entity::Lead said;
        if (leash.type == nbt::kCompound && uuid_of(leash.get("UUID"), said.who))
            said.at = entity::Lead::kSaid, out.lead = said;
        else if (leash.type != nbt::kCompound && three_ints(leash, said.block))
            said.at = entity::Lead::kFence, out.lead = said;
    }
    if (info.mob) {
        if (flag(tag, "NoAI")) c.bits |= cold::kNoAi;
        if (flag(tag, "PersistenceRequired")) c.bits |= cold::kPersistent;
        if (flag(tag, "LeftHanded")) c.bits |= cold::kLeftHanded;
        if (flag(tag, "CanPickUpLoot")) c.bits |= cold::kPickUpLoot;
        // "lootTable = input.read("DeathLootTable", LootTable.KEY_CODEC); lootTableSeed = input.getLongOr(.., 0)"
        c.death_table = loot_name(tag.get("DeathLootTable"));
        if (const nbt::Tag seed = tag.get("DeathLootTableSeed"); seed.numeric()) c.death_seed = seed.as_long();
        // "dropChances = input.read("drop_chances", DropChances.CODEC).orElse(DropChances.DEFAULT)"
        equipment::read_drop_chances(tag.get("drop_chances"), c.drop_chance);
        // "homeRadius = input.getIntOr("home_radius", -1); if (homeRadius >= 0) homePosition = input.read("home_pos",
        // BlockPos.CODEC).orElse(BlockPos.ZERO)" - and hasHome is "homeRadius != -1".
        if (const i32 radius = number(tag, "home_radius", -1); radius != -1) {
            entity::Home& home = out.home.emplace();
            if (i32 at[3]; radius >= 0 && three_ints(tag.get("home_pos"), at)) std::copy_n(at, 3, home.at);
            home.radius = radius;
        }
    }
    if (info.ageable) {
        c.age = number(tag, "Age", 0);
        c.forced_age = number(tag, "ForcedAge", 0);
        if (flag(tag, "AgeLocked")) c.bits |= cold::kAgeLocked;
    }
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassAnimal)) {
        // Animal.readAdditionalSaveData: "InLove", and who it was that fed it ("LoveCause": EntityReference - four ints). Of
        // each that is one here - a frog and a camel husk too, which are never young and have no age read of them.
        out.in_love = number(tag, "InLove", 0);
        out.has_love_cause = uuid_of(tag.get("LoveCause"), out.love_cause);
    }
    // Cow, Pig, Chicken.readAdditionalSaveData: VariantUtils.readVariant - "variant", by name - and "sound_variant";
    // MushroomCow's: "Type", by its Variant's name. A name the registry has not is as none.
    if (const entity::Variants kinds = entity::variants_of(type); kinds.data != entity::kNoData) {
        const bool mooshroom = type == entity_type::kMooshroom;
        c.variant = named_entry(tag, mooshroom ? "Type" : "variant", kinds.names, !mooshroom);
        if (kinds.sound_data != entity::kNoData) c.sound = named_entry(tag, "sound_variant", kinds.sound_names, true);
        // "stewEffects = input.read("stew_effects", SuspiciousStewEffects.CODEC).orElse(null)"
        if (mooshroom)
            if (const nbt::Tag stew = tag.get("stew_effects")) {
                base::ByteBuf value;
                if (item::stew_effects_from_nbt(stew, value)) c.stew.assign(value.data, value.data + value.len);
            }
        // (A mooshroom's is "orElse(DEFAULT)"; of the others "ifPresent": where none is named it is what it was.)
        out.no_variant = !mooshroom && !c.variant, out.no_sound = !c.sound;
        if (!c.variant) c.variant = kinds.made_as();
        if (!c.sound) c.sound = kinds.sounds_as();
        // (Cold keeps none where it is the one its kind is made as: who is saved whole and read again is as it was.)
        if (c.variant == kinds.standard + 1) c.variant = 0;
        if (c.sound == kinds.sound_standard + 1) c.sound = 0;
    }
    if (type == entity_type::kSheep) {  // Sheep.readAdditionalSaveData: "Sheared" (getBooleanOr), "Color" - or white
        c.wool = static_cast<u8>(dye_or(tag, "Color", 0) | (bool_or(tag, "Sheared", false) ? 16 : 0));
    } else if (type == entity_type::kChicken) {  // Chicken's: "IsChickenJockey" (getBooleanOr), "EggLayTime"
        out.chicken_jockey = bool_or(tag, "IsChickenJockey", false);
        if (const nbt::Tag lay = tag.get("EggLayTime"); lay.numeric()) out.egg_time = lay.int_value(), out.has_egg_time = true;
    } else if (type == entity_type::kArmadillo) {  // Armadillo's: "state" (ArmadilloState.CODEC: a name), "scute_time"
        if (const nbt::Tag state = tag.get("state"); state.type == nbt::kString)
            c.state = static_cast<u8>(armadillo_state_named(nbt::to_utf8(state.str())));
        if (const nbt::Tag scute = tag.get("scute_time"); scute.numeric())
            out.scute_time = scute.int_value(), out.has_scute_time = true;
    } else if (type == entity_type::kPolarBear) {  // PolarBear.readAdditionalSaveData: "readPersistentAngerSaveData"
        read_anger(tag, out);
    } else if (type == entity_type::kGoat) {
        // Goat.readAdditionalSaveData: "IsScreamingGoat" (or false), "HasLeftHorn" and "HasRightHorn" (or true)
        if (bool_or(tag, "IsScreamingGoat", false)) c.state |= entity::goat::kScreaming;
        if (!bool_or(tag, "HasLeftHorn", true)) c.state |= entity::goat::kNoLeftHorn;
        if (!bool_or(tag, "HasRightHorn", true)) c.state |= entity::goat::kNoRightHorn;
    } else if (type == entity_type::kCreaking) {
        // Creaking.readAdditionalSaveData: "input.read("home_pos", BlockPos.CODEC).ifPresent(this::setTransient)"
        if (i32 home[3]; three_ints(tag.get("home_pos"), home)) {
            c.state |= entity::creaking::kHasHome;
            std::copy_n(home, 3, c.home_pos);
        }
    } else if (type == entity_type::kShulker) {
        // Shulker.readAdditionalSaveData: "AttachFace" (Direction.LEGACY_ID_CODEC: "from3DDataValue", the byte folded
        // into the six), "Peek" and "Color" as they are - a colour that is none of the sixteen is none.
        const nbt::Tag at = tag.get("AttachFace");
        const i32 face = at.numeric() ? static_cast<i8>(at.as_int()) % 6 : 0;
        c.attach = static_cast<u8>(face < 0 ? -face : face);
        c.state = static_cast<u8>(number(tag, "Peek", 0));
        const i32 colour = static_cast<i8>(number(tag, "Color", 16));
        c.variant = colour >= 0 && colour <= 15 ? static_cast<u8>(colour + 1) : u8{0};
    } else if (type == entity_type::kSnowGolem) {
        // SnowGolem.readAdditionalSaveData: "setPumpkin(input.getBooleanOr("Pumpkin", true))".
        if (!bool_or(tag, "Pumpkin", true)) c.monster |= cold::kSheared;
    } else if (type == entity_type::kIronGolem) {
        // IronGolem.readAdditionalSaveData: "setPlayerCreated(input.getBooleanOr("PlayerCreated", false))", then
        // "readPersistentAngerSaveData".
        if (bool_or(tag, "PlayerCreated", false)) c.monster |= cold::kPlayerCreated;
        read_anger(tag, out);
    } else if (entity::is_camel(type)) {
        // AbstractHorse.readAdditionalSaveData: "setEating(getBooleanOr("EatingHaystack", false))", "Bred", "Temper",
        // "Tame" (its "Owner" is nobody's: left out); then Camel's: "LastPoseTick" (getLongOr(.., 0)).
        c.horse = static_cast<u8>((bool_or(tag, "EatingHaystack", false) ? entity::horse::kEating : 0) |
                                  (bool_or(tag, "Bred", false) ? entity::horse::kBred : 0) |
                                  (bool_or(tag, "Tame", false) ? entity::horse::kTame : 0));
        c.temper = number(tag, "Temper", 0);
        if (const nbt::Tag at = tag.get("LastPoseTick"); at.numeric()) c.last_pose_tick = at.long_value();
    } else if (type == entity_type::kHoglin) {
        // Hoglin.readAdditionalSaveData: "getBooleanOr("IsImmuneToZombification", false)", "getIntOr("TimeInOverworld", 0)",
        // "getBooleanOr("CannotBeHunted", false)".
        if (bool_or(tag, "IsImmuneToZombification", false)) c.monster |= cold::kImmuneToZombification;
        out.time_in_overworld = number(tag, "TimeInOverworld", 0);
        out.cannot_be_hunted = bool_or(tag, "CannotBeHunted", false);
    }
    // Villager, ZombieVillager.readAdditionalSaveData: "input.read("VillagerData", VillagerData.CODEC)" - {type, profession,
    // level}, each "orElse" what one is made with: plains, none, 1. (A zombie villager is made of any trade, by each client for
    // itself: so what a tag says of one is always told. Its record's constructor: "Math.max(1, level)".) What is said is not
    // settled by its biome any more ("if (input.getBooleanOr("VillagerDataFinalized", false) || villagerData.isPresent())
    // setVillagerDataFinalized(true)"). A zombie villager of which that is not said keeps the trade it was made with - where it
    // is said to be settled, and not as what, vanilla draws it another and tells of it: which here is the one it has, and told.
    static_assert(entity::kPlainsVillager == gen::villager_type::kPlains && gen::villager_profession::kNone == 0);
    if (entity::villager_data_of(type) != entity::kNoData)
        c.villager_settled = tag.get("VillagerData").type == nbt::kCompound || bool_or(tag, "VillagerDataFinalized", false);
    if (const nbt::Tag data = tag.get("VillagerData");
        data.type == nbt::kCompound && entity::villager_data_of(type) != entity::kNoData) {
        out.has_villager = true;
        const u8 kind = named_entry(data, "type", gen::villager_type::kNames, true);
        const u8 trade = named_entry(data, "profession", gen::villager_profession::kNames, true);
        const nbt::Tag level = data.get("level");
        c.be_villager(type, kind ? static_cast<u8>(kind - 1) : static_cast<u8>(gen::villager_type::kPlains),
                      trade ? static_cast<u8>(trade - 1) : static_cast<u8>(gen::villager_profession::kNone),
                      level.numeric() ? level.as_int() : 1);
    } else if (type == entity_type::kZombieVillager) {
        out.no_trade = true;
        if (c.villager_settled) c.villager_level = 1;
    }
    read_bucketed_tag(type, tag, c);  // (server/items/mob_buckets.cpp)
    // LivingEntity.readAdditionalSaveData: "input.read("Brain", Brain.Packed.CODEC).ifPresent(packed -> brain =
    // makeBrain(packed))" - of a kind that thinks with one.
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob && mobs::kMobs[mob].brain != mobs::kNoBrain)
        out.has_brain = read_brain_tag(tag, out.memories);
    // A monster's class (server/mobs/mob_monsters.cpp): Zombie's "IsBaby" and "CanBreakDoors", its drowningTracker's
    // "InWaterTime" and "DrownedConversionTime", its freezingTracker's "FreezingTime" and "FrostbiteConversionTime" - of one that
    // has no use for a tracker nothing is read (Game::monster_loaded) -; Skeleton's tracker; Bogged's "sheared"; Creeper's
    // "powered", "ignited", "Fuse" and "ExplosionRadius"; Endermite's "Lifetime".
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassMonster)) {
        const mobs::ClassMask classes = mobs::kMobs[mob].classes;
        if (classes & mobs::kClassZombie) {
            if (flag(tag, "IsBaby")) c.monster |= cold::kBabyZombie;
            if (flag(tag, "CanBreakDoors")) c.monster |= cold::kBreaksDoors;
            out.affliction_time = number(tag, "InWaterTime", 0);              // ConversionTracker.readAdditionalSaveData:
            out.conversion_time = number(tag, "DrownedConversionTime", -1);   // "getIntOr(..., 0)", "(..., -1)"
            out.freezing_time = number(tag, "FreezingTime", 0);
            out.frostbite_time = number(tag, "FrostbiteConversionTime", -1);
            if (classes & mobs::kClassZombifiedPiglin) read_anger(tag, out);  // ZombifiedPiglin.readAdditionalSaveData
        } else if (classes & mobs::kClassSkeleton) {  // its freezingTracker's "FreezingTime", "StrayConversionTime"
            out.affliction_time = number(tag, "FreezingTime", 0);
            out.conversion_time = number(tag, "StrayConversionTime", -1);
        } else if (classes & (mobs::kClassZoglin | mobs::kClassPiglin)) {
            // Zoglin.readAdditionalSaveData: "getBooleanOr("IsBaby", false)" - and Piglin's, whose other keys its hook reads: how
            // large it is, is asked before it is there (size_to_be).
            if (flag(tag, "IsBaby")) c.monster |= cold::kBabyZombie;
        } else if (classes & mobs::kClassBogged) {  // Bogged.readAdditionalSaveData: "getBooleanOr("sheared", false)"
            if (flag(tag, "sheared")) c.monster |= cold::kSheared;
        } else if (classes & mobs::kClassEnderman) {
            // Enderman.readAdditionalSaveData: "carriedBlockState" (BlockState.CODEC; "filter(state -> !state.isAir())")
            // and NeutralMob.readPersistentAngerSaveData: "anger_end_time" - else the old "AngerTime" -, "angry_at".
            if (world::BlockState carried; block_state_of(tag.get("carriedBlockState"), carried) && !world::is_air(carried))
                c.carried = carried;
            read_anger(tag, out);
        } else if (classes & mobs::kClassCreeper) {
            if (flag(tag, "powered")) c.monster |= cold::kPowered;
            if (flag(tag, "ignited")) c.monster |= cold::kIgnited;
            out.creeper_fuse = static_cast<i16>(number(tag, "Fuse", 30));
            out.creeper_radius = static_cast<i8>(number(tag, "ExplosionRadius", 3));  // (getByteOr: of 200, -56)
        } else if (classes & mobs::kClassEndermite) {  // Endermite.readAdditionalSaveData: "getIntOr("Lifetime", 0)"
            out.lifetime = number(tag, "Lifetime", 0);
        }
    }
    if (hooks_of(type).neutral) read_anger(tag, out);  // (whoever says by a hook that it is a NeutralMob)
    // PatrollingMonster, Raider and Vindicator.readAdditionalSaveData (server/mobs/mob_vindicator.cpp).
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob && (mobs::kMobs[mob].classes & mobs::kClassRaider))
        out.raider = read_raider_tag(tag);
    if (type == entity_type::kEnderDragon) {
        // EnderDragon.readAdditionalSaveData: "input.getInt("DragonPhase").ifPresent(...)", "getIntOr("DragonDeathTime", 0)",
        // "getFloatOr("sitting_damage_received", 0.0f)".
        if (const nbt::Tag phase = tag.get("DragonPhase"); phase.numeric())
            out.dragon.phase = phase.int_value(), out.dragon.has_phase = true;
        out.dragon.death_time = number(tag, "DragonDeathTime", 0);
        if (const nbt::Tag taken = tag.get("sitting_damage_received"); taken.numeric())
            out.dragon.sitting_damage = taken.as_float();
    }
    // ---- the kinds that are something of their own
    if (type == entity_type::kArmorStand) {
        out.invisible = flag(tag, "Invisible");
        if (out.invisible) c.bits |= cold::kInvisible;
        if (flag(tag, "ShowArms")) c.bits |= cold::kShowArms;
        if (flag(tag, "NoBasePlate")) c.bits |= cold::kNoBasePlate;
        c.disabled_slots = number(tag, "DisabledSlots", 0);
        if (flag(tag, "Small") || flag(tag, "Marker")) {  // another box, or none at all
            why = "Armor stands that are small or markers";
            return false;
        }
        if (const nbt::Tag pose = tag.get("Pose"); pose.type == nbt::kCompound) {
            out.has_pose = true;
            for (u32 i = 0; i < 6; ++i) {
                if (!doubles_of(pose.get(kPoseNames[i]), v)) continue;
                for (double& d : v) {  // Rotations' constructor: "Float.isInfinite(x) || Float.isNaN(x) ? 0.0f : x % 360.0f"
                    const float f = static_cast<float>(d);
                    d = std::isfinite(f) ? std::fmod(f, 360.0f) : 0.0f;
                }
                // (A rotation that is the one a stand has anyway is no news to anybody.)
                if (static_cast<float>(v[0]) == kDefaultPose[i][0] && static_cast<float>(v[1]) == kDefaultPose[i][1] &&
                    static_cast<float>(v[2]) == kDefaultPose[i][2])
                    continue;
                for (u32 k = 0; k < 3; ++k) c.pose[i][k] = static_cast<float>(v[k]);
                c.posed |= static_cast<u8>(1u << i);
            }
        }
    } else if (type == entity_type::kItem) {
        // (Whom a sculk shrieker warns: Game::player_behind. Who picks it up asks for it too, for an advancement
        // (Game::item_picked_up), and so does `/execute on origin`.)
        if (!uuid_of(tag.get("Thrower"), out.item_thrower)) out.item_thrower = {};
        c.has_taker = uuid_of(tag.get("Owner"), c.taker);
        if (const nbt::Tag stack = tag.get("Item")) {
            const item::Verdict r = item::stack_from_nbt(stack, out.item, true);
            if (r == item::Verdict::kUnsupported) {
                why = "Items with components this server does not read";
                return false;
            }
        }
        out.item_age = short_or(tag, "Age", 0);  // ItemEntity.readAdditionalSaveData: three shorts
        out.pickup_delay = short_or(tag, "PickupDelay", 0);
        out.item_health = short_or(tag, "Health", 5);
    } else if (type == entity_type::kExperienceOrb) {
        // ExperienceOrb.readAdditionalSaveData: three shorts, and a count that is one where it is no positive number.
        out.orb_health = static_cast<i16>(number(tag, "Health", 5));
        out.orb_age = static_cast<i16>(number(tag, "Age", 0));
        out.orb_value = static_cast<i16>(number(tag, "Value", 0));
        const nbt::Tag count = tag.get("Count");
        out.orb_count = count.numeric() && count.as_int() > 0 ? count.as_int() : 1;  // ExtraCodecs.POSITIVE_INT
    } else if (type == entity_type::kTnt) {
        out.fuse = short_or(tag, "fuse", 80);
        out.lit_by.some = uuid_of(tag.get("owner"), out.lit_by.id);
    } else if (entity::is_attached(type)) {
        if (!read_hung_tag(type, tag, out, why)) return false;  // server/entities/hanging.cpp
    } else if (type == entity_type::kEndCrystal) {
        // EndCrystal.readAdditionalSaveData: "input.read("beam_target", BlockPos.CODEC).orElse(null)", "getBooleanOr(
        // "ShowBottom", true)". (A place no world reaches is kept as the wire packs it: Store::set_crystal_beam.)
        out.has_beam = three_ints(tag.get("beam_target"), out.beam);
        out.show_bottom = bool_or(tag, "ShowBottom", true);
    } else if (type == entity_type::kFallingBlock) {
        if (world::BlockState falling; block_state_of(tag.get("BlockState"), falling)) {
            out.falling = falling;
            out.has_falling = true;
        }
        out.falling_time = number(tag, "Time", 0);
        // "defaultHurtEntities = blockState.is(BlockTags.ANVIL); hurtEntities = input.getBooleanOr("HurtEntities",
        // defaultHurtEntities)"
        const bool anvil = out.has_falling && world::is(out.falling, world::tag::block::kAnvil);
        out.falling_hurts = bool_or(tag, "HurtEntities", anvil);
        out.falling_per_distance = float_or(tag, "FallHurtAmount", 0.0f);
        out.falling_most = number(tag, "FallHurtMax", 40);
        out.drop_item = bool_or(tag, "DropItem", true);
        out.cancel_drop = flag(tag, "CancelDrop");
    } else if (const u8 kind = shot_kind(type); kind != kNoShot) {
        // Projectile.readAdditionalSaveData: who shot it (EntityReference: UUIDUtil.CODEC - four ints), whether it
        // is clear of them, whether it has had a tick.
        // (An EyeOfEnder is no Projectile, and is nobody's whatever its tag says.)
        out.shot_has_owner = kind != kShotEye && uuid_of(tag.get("Owner"), out.shot_owner);
        out.shot_left_owner = flag(tag, "LeftOwner");
        out.shot_has_been_shot = flag(tag, "HasBeenShot");
        if (kind == kShotBullet) {
            // ShulkerBullet.readAdditionalSaveData: "Steps", "TXD", "TYD", "TZD" - nought where there is none -, "Dir"
            // (Direction.LEGACY_ID_CODEC; none: no way), "Target" (EntityReference.read: a UUID).
            out.bullet_steps = number(tag, "Steps", 0);
            static constexpr std::string_view kSteer[3] = {"TXD", "TYD", "TZD"};
            for (u32 a = 0; a < 3; ++a)
                if (const nbt::Tag d = tag.get(kSteer[a]); d.numeric() && std::isfinite(d.as_double()))
                    out.bullet_steer[a] = d.as_double();
            if (const nbt::Tag dir = tag.get("Dir"); dir.numeric()) {
                const i32 face = static_cast<i8>(dir.as_int()) % 6;
                out.bullet_dir = static_cast<u8>(face < 0 ? -face : face);
            }
            out.bullet_has_target = uuid_of(tag.get("Target"), out.bullet_target);
        }
        // AbstractHurtingProjectile: "accelerationPower = input.getDoubleOr("acceleration_power", 0.1)" - what is no
        // number is 0.1 here (vanilla would have it fly to nowhere).
        if (hurting_kind(kind))
            if (const nbt::Tag power = tag.get("acceleration_power"); power.numeric() && std::isfinite(power.as_double()))
                c.power = power.as_double();
        // LargeFireball: "explosionPower = input.getByteOr("ExplosionPower", (byte) 1)"
        if (kind == kShotLargeFireball) out.explosion_power = static_cast<i8>(byte_or(tag, "ExplosionPower", 1));
        // WitherSkull: "setDangerous(input.getBooleanOr("dangerous", false))"
        if (kind == kShotWitherSkull) out.skull_dangerous = flag(tag, "dangerous");
        // ThrowableItemProjectile: "Item" - AbstractArrow: "item", the stack it is picked up as.
        // FireworkRocketEntity: "FireworksItem", all of it.
        if (const nbt::Tag stack = tag.get(kind == kShotRocket ? "FireworksItem"
                                           : arrow_kind(kind)  ? "item"
                                                               : "Item");
            stack && has_item(kind)) {
            const item::Verdict r = item::stack_from_nbt(stack, out.item, true);
            if (r == item::Verdict::kUnsupported) {
                why = "Items with components this server does not read";
                return false;
            }
        }
        if (kind == kShotRocket) {
            // FireworkRocketEntity.readAdditionalSaveData. (Whom it is attached to is not kept.)
            out.rocket_life = number(tag, "Life", 0), out.rocket_lifetime = number(tag, "LifeTime", 0);
            out.rocket_at_angle = flag(tag, "ShotAtAngle");
        }
        if (arrow_kind(kind)) {
            // AbstractArrow.readAdditionalSaveData. ("getByteOr("PierceLevel", 0)"; "SoundEvent" by its name: what an arrow
            // sounds like, or a trident, where that is none.)
            out.arrow_pierce = static_cast<i8>(byte_or(tag, "PierceLevel", 0));
            u32 heard = kind == kShotTrident ? proto::gen::sound::kItemTridentHitGround : proto::gen::sound::kEntityArrowHit;
            if (const nbt::Tag sound = tag.get("SoundEvent"); sound.type == nbt::kString)
                heard = sound_event_id(nbt::to_utf8(sound.str()), heard);
            out.arrow_sound = heard == proto::gen::sound::kEntityArrowHit ? kNone : heard;
            // ThrownTrident's: "dealtDamage = input.getBooleanOr("DealtDamage", false)" - how hard it is drawn back goes by its
            // stack ("entityData.set(ID_LOYALTY, getLoyaltyFromItem(getPickupItemStackOrigin()))").
            if (kind == kShotTrident) out.trident_dealt = flag(tag, "DealtDamage");
            out.arrow_life = static_cast<i16>(number(tag, "life", 0));
            out.arrow_shake = number(tag, "shake", 0) & 255;
            out.arrow_in_ground = flag(tag, "inGround");
            out.arrow_crit = flag(tag, "crit");
            if (const nbt::Tag damage = tag.get("damage"); damage.numeric()) out.arrow_damage = damage.as_double();
            if (kind == kShotSpectral) out.arrow_duration = number(tag, "Duration", kSpectralDuration);  // SpectralArrow's
            // Pickup.LEGACY_CODEC (Codec.BYTE): the ordinal as a byte, and "pickup" of no such kind is DISALLOWED's.
            const nbt::Tag pickup = tag.get("pickup");
            out.arrow_pickup = pickup.numeric() ? static_cast<i8>(pickup.as_int()) : 0;
            if (out.arrow_pickup < kPickupDisallowed || out.arrow_pickup > kPickupCreativeOnly)
                out.arrow_pickup = kPickupDisallowed;
            if (const nbt::Tag weapon = tag.get("weapon")) {
                const item::Verdict r = item::stack_from_nbt(weapon, out.arrow_weapon, true);
                if (r == item::Verdict::kUnsupported) {
                    why = "Items with components this server does not read";
                    return false;
                }
            }
            // "inBlockState": BlockState.CODEC.
            if (world::BlockState in; block_state_of(tag.get("inBlockState"), in)) {
                out.arrow_block = in;
                out.arrow_has_block = true;
            }
        }
    }
    if (type == entity_type::kAreaEffectCloud && !read_cloud_tag(tag, out.cloud, why))
        return false;  // (server/entities/clouds.cpp)
    if (type == entity_type::kEvokerFangs) out.fangs = read_fangs_tag(tag);
    if (type == entity_type::kOminousItemSpawner && !read_item_spawner_tag(tag, out.item_spawner, why))
        return false;  // (server/entities/item_spawners.cpp)
    out.has_cold = !c.name.empty() || !c.data.empty() || !c.tags.empty() || c.age || c.forced_age || c.air != entity::kFullAir ||
                   c.portal_cooldown || c.ticks_frozen || c.disabled_slots || c.fire || c.bits || c.posed || c.variant ||
                   c.sound || c.wool || c.monster || c.state || c.attach || c.carried || c.absorption != 0.0f || c.power != 0.1 ||
                   c.horse || c.temper || c.last_pose_tick ||
                   std::any_of(std::begin(c.worn), std::end(c.worn), [](const ItemStack& s) { return !s.empty(); }) ||
                   !equipment::default_drop_chances(c.drop_chance) || c.has_taker;
    if (c.villager_level || c.villager_settled || c.horse_variant || c.mount || c.llama_strength || c.safe_until || c.figure ||
        c.from_bucket || !c.unread.empty() || !c.death_table.empty() || c.death_seed || !c.stew.empty() || c.tame ||
        c.told_to_sit || c.owner.some)
        out.has_cold = true;
    return true;
}

// Entity.setNoGravity(true), of whom a tag or a record says it: it falls no more (Entity.getGravity), if it moves here. An armor
// stand is without physics for it (ArmorStand.readAdditionalSaveData: "noPhysics = !hasPhysics()", which is "!isMarker() &&
// !isNoGravity()", and no marker is made here): what pushes it pushes it through everything, a shulker's lid leaves it where it
// is, blocks do nothing to it, and it goes nowhere by itself (Game::tick_living).
void Game::take_gravity(u32 slot) {
    namespace gp = proto::gen::physics;
    ents_.set_no_gravity(ents_.by_slot(slot), true);
    if (slot >= movers_.size() || movers_[slot].kind == gp::kMoverNone) return;
    movers_[slot].body.no_gravity = true;
    if (movers_[slot].kind == gp::kMoverArmorStand) movers_[slot].body.no_physics = true;
}

// Entity.setNoGravity(false), of one that is in the world: what a tag took of it, it has again. (What nothing here moves keeps
// the flag: that is not vanilla's NoGravity.)
void Game::give_gravity(u32 slot) {
    namespace gp = proto::gen::physics;
    const bool moves = slot < movers_.size() && movers_[slot].kind != gp::kMoverNone;
    if (!moves && !is_shot(slot) && !is_cloud(slot) && !is_item_spawner(slot)) return;
    ents_.set_no_gravity(ents_.by_slot(slot), false);
    if (!moves) return;
    movers_[slot].body.no_gravity = false;
    if (movers_[slot].kind == gp::kMoverArmorStand) movers_[slot].body.no_physics = false;
}

// Of a zombie villager that is what it was made as nobody is told, and that it was saved and is loaded over changes nothing: the
// data that is set is the data it has.
void Game::keep_untold_trade(u32 row, EntityTag& read) const {
    const entity::Cold* const had = ents_.cold(row);
    if (had && !had->villager_level && read.cold.villager_level == 1 && read.cold.villager_type == had->villager_type &&
        read.cold.villager_profession == had->villager_profession)
        read.cold.villager_level = 0;
}

// What a tag is the whole of is replaced as one is loaded (apply_entity_tag); what is no tag's - what sticks in it, what its
// goals and its class show of it, how far it is with what it does - is as it `had` it.
void Game::keep_untold(const entity::Cold& had, u32 type, EntityTag& t) {
    entity::Cold& c = t.cold;
    c.arrows = had.arrows, c.stingers = had.stingers;
    c.bits |= had.bits & cold::kEffectAmbience;
    // ("if (input.getBooleanOr("ignited", false)) ignite()": a creeper that is lit no tag puts out.)
    c.monster |= had.monster & (cold::kAggressive | cold::kIgnited | cold::kSwelling | cold::kClimbing | cold::kConverting |
                                cold::kFreezing | cold::kCreepy | cold::kStaredAt | cold::kCharged | cold::kStanding);
    c.horse |= had.horse & (entity::horse::kStanding | entity::horse::kOpenMouth);
    c.mount |= had.mount & (entity::mount::kDash | entity::mount::kSuffocating);
    c.boost_time = had.boost_time;
    c.tongue_target = had.tongue_target;
    c.drop_seed_at = had.drop_seed_at;
    if (type == entity_type::kSniffer) c.state = had.state;
    // "input.read("Pose", ArmorStandPose.CODEC).ifPresent(..)"
    if (type == entity_type::kArmorStand && !t.has_pose) {
        c.posed = had.posed;
        std::copy(&had.pose[0][0], &had.pose[0][0] + 18, &c.pose[0][0]);
    }
    // "if (input.getBooleanOr("VillagerDataFinalized", false) || villagerDataOptional.isPresent())": else it is what it was.
    if (entity::villager_data_of(type) != entity::kNoData && !t.has_villager && !c.villager_settled) {
        c.villager_type = had.villager_type, c.villager_profession = had.villager_profession;
        c.villager_level = had.villager_level, c.villager_settled = had.villager_settled;
    }
}

// What a tag said, onto the entity that was made for it - or onto one that is more than made: a spawn egg's mob, which
// finalizeSpawn has drawn over and dressed (load_over). What the tag's keys are the whole of is replaced: its Cold, its
// effects, its own state behind its mind; and what is put over what is there, as vanilla puts it, stays under that: its
// attributes.
// (Of one that is in the world some of it takes another out of it, or puts one there - a knot nobody is tied to any more, what a
// turtle drops that is grown -, and rows move: it is asked for again behind each of those.)
void Game::apply_entity_tag(u32 slot, EntityTag&& t) {
    u32 row = ents_.by_slot(slot);
    if (t.has_motion) {
        ents_.vx[row] = t.motion[0], ents_.vy[row] = t.motion[1], ents_.vz[row] = t.motion[2];
        if (LIKELY(!t.live)) tracker_.created_with_velocity(row);
    }
    // Entity.load: "setYRot(rotation.x); setXRot(rotation.y)" - whose pitch is held to a quarter turn -, "setYHeadRot(getYRot());
    // setYBodyRot(getYRot())" - in this order: a goat's head goes only so far from where its body was - and in the end
    // "setRot(getYRot(), getXRot())": of its own yaw what whole turns leave of it.
    if (t.has_pitch) ents_.pitch[row] = phys::clamp_pitch(t.pitch);
    if (t.has_yaw) {
        ents_.yaw[row] = t.yaw;
        set_head_yaw(row, t.yaw);
    }
    if (slot < item_of_slot_.size() && item_of_slot_[slot] != kNone) set_item_thrower(slot, t.item_thrower);
    if (UNLIKELY(t.lit_by.some)) tnt_lit_.make(slot) = t.lit_by;
    if (ai::Mind* mind = mind_of(slot)) mind->body_yaw = ents_.yaw[row];
    if (t.has_yaw) ents_.yaw[row] = std::fmod(t.yaw, 360.0f);
    if ((t.has_yaw || t.has_pitch) && LIKELY(!t.live)) tracker_.created_turned(row);
    if (t.on_ground)
        ents_.flags[row] |= entity::flag::kOnGround;
    else if (UNLIKELY(t.live))
        ents_.flags[row] &= static_cast<u16>(~entity::flag::kOnGround);
    if (LIKELY(!t.live)) tracker_.created_on_ground(row);
    if (t.no_gravity)
        take_gravity(slot);
    else if (UNLIKELY(t.live))
        give_gravity(slot);
    // (Whose lead it is, is looked for with its first tick - or its next: Game::restore_lead. "if (getLeashData() != null &&
    // newLeashData == null) removeLeash()": who sees one that was on a lead sees it on none.)
    if (UNLIKELY(t.lead.has_value()))
        ents_.leads.make(slot) = *t.lead;
    else if (LIKELY(!t.live) || !let_go(slot, false))
        ents_.leads.drop(slot);
    row = ents_.by_slot(slot);
    if (UNLIKELY(t.home.has_value()))
        set_home(slot, {t.home->at[0], t.home->at[1], t.home->at[2]}, t.home->radius);
    else
        clear_home(slot);
    Locator::take_icon(*this, row, t.icon);  // "orElseGet(Waypoint.Icon::new)"
    if (UNLIKELY(ents_.type[row] == entity_type::kEndCrystal)) {
        const BlockPos beam{t.beam[0], t.beam[1], t.beam[2]};
        set_beam_target(row, t.has_beam ? &beam : nullptr);
        ents_.set_crystal_bottom(row, t.show_bottom);
    }
    if (UNLIKELY(ents_.type[row] == entity_type::kEvokerFangs)) load_fangs(slot, t.fangs);
    if (t.glowing) ents_.set_shared_flag(row, 6, true);    // Entity.FLAG_GLOWING
    if (t.invisible) ents_.set_shared_flag(row, 5, true);  // FLAG_INVISIBLE
    if (UNLIKELY(t.live)) {
        // setGlowingTag: "setSharedFlag(6, isCurrentlyGlowing())", which an effect may say as well.
        if (!t.glowing) ents_.set_shared_flag(row, 6, ents_.effects.has(slot, proto::gen::effect::kGlowing));
        if (!t.invisible && ents_.type[row] == entity_type::kArmorStand) ents_.set_shared_flag(row, 5, false);
    }
    // Entity.load, of its `Team`: "success = team != null && scoreboard.addPlayerToTeam(getStringUUID(), team); if (!success)
    // LOGGER.warn(...)". (No entity is written with one: whose it is the team knows.)
    if (UNLIKELY(t.team.has_value()) && !Teams::join(*this, row, *t.team))
        LOG_WARN("Unable to add entity to team \"%.*s\" (that team probably doesn't exist)",
                 static_cast<int>(std::min<usize>(t.team->size(), 64)), t.team->c_str());
    if (UNLIKELY(hangs(row))) apply_hung_tag(slot, t);
    if (slot < movers_.size() && movers_[slot].kind != proto::gen::physics::kMoverNone) {
        movers_[slot].body.fall_distance = t.fall_distance;
        movers_[slot].body.fire_ticks = t.cold.fire;  // (from here on the body's: Game::fire_of)
        // Entity.load: onGround is what the tag says - what it stands on, its first move finds.
        if (t.on_ground || UNLIKELY(t.live)) movers_[slot].body.on_ground = t.on_ground;
    }
    // LivingEntity.readAdditionalSaveData: "getAttributes().apply(...)" - an attribute its type
    // has not is passed over - then "setHealth(input.getFloatOr("Health", getMaxHealth()))": a
    // health that is held to what it may be now, and is all of that where the tag names none.
    bool healthy = false;
    float health = 0.0f;
    // What was kept of the tag for the hooks of its classes (keep_saved) - of which some is read ahead of all that: a cube's
    // size.
    const std::vector<u8> own_keys = std::move(t.own_keys);
    nbt::Doc own_doc;
    const bool has_own = !own_keys.empty() && own_doc.parse(own_keys, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
    const nbt::Tag own_tag = has_own ? own_doc.root() : nbt::Tag{};
    if (const auto fn = hooks_of(ents_.type[row]).loading; UNLIKELY(fn != nullptr)) {
        fn(*this, row, own_tag);
        row = ents_.by_slot(slot);
    }
    if (entity_type::kInfo[ents_.type[row]].living) {
        take_kept_attributes(slot, t.kept_attributes);
        if (!t.attributes.empty()) {
            for (const TagAttribute& a : t.attributes)
                if (ents_.attrs.has(slot, a.attribute)) ents_.attrs.apply(slot, a.attribute, a.base, a.modifiers);
            attributes_loaded(row);
        }
        const float most = max_health(row);
        health = t.has_health ? std::clamp(t.health, 0.0f, most) : most;
        healthy = health != type_health(ents_.type[row]);  // (else it is as its type is made: nothing to keep)
    }
    // "activeEffects.put(...)" of each, with no hook: their modifiers came with the attributes.
    std::vector<entity::Active> effects = std::move(t.effects);
    // What its classes keep behind its mind: Animal.inLove, Chicken.eggTime.
    if (t.in_love != 0 || t.has_love_cause || UNLIKELY(t.live))
        set_love_time(row, t.in_love, t.has_love_cause ? &t.love_cause : nullptr, t.cold.age != 0);
    if (UNLIKELY(t.live) && !t.has_love_cause) forget_love_cause(row);  // ("loveCause = EntityReference.read(..)": null)
    if (UNLIKELY(ents_.type[row] == entity_type::kChicken)) set_chicken_jockey(row, t.chicken_jockey);
    if (t.has_egg_time) set_egg_time(row, t.egg_time);
    if (t.has_brain) load_brain(row, t.memories);
    const bool has_scute_time = t.has_scute_time;
    const i32 scute_time = t.scute_time;
    const i32 time_in_overworld = t.time_in_overworld;
    const bool cannot_be_hunted = t.cannot_be_hunted;
    // Who hurt it (LivingEntity.lastHurtByMob, lastHurtByPlayer): looked for by the UUID when it is asked for, not now - its
    // chunk may be the next to come. And since when, in its own ticks: of which it has had none (Entity.tickCount is nought
    // as it is read).
    if (entity_type::kInfo[ents_.type[row]].living && slot < movers_.size()) {
        entity::Vitals& v = movers_[slot].vitals;
        const bool was_at_rest = v.at_rest();
        v.by_mob_tick = java_sub(tick_count(row), t.hurt_by_ticks);
        v.by_mob = {t.hurt_by, 0, t.has_hurt_by};
        v.by_player = t.hurt_by_player, v.by_player_time = t.hurt_by_player_time;
        // (Two shorts, of which nothing here counts more than a byte holds: what is below nought is over.)
        v.hurt_time = static_cast<u8>(std::clamp(t.hurt_time, 0, 255)),
        v.death_time = static_cast<u8>(std::clamp(t.death_time, 0, 255));
        // (What nothing ticks has its counters looked at beside the others' ticks from then on, as from a hit: hurt_living. And
        // one whose tag says that it is dead - "Health:0f" - has its death counted.)
        const bool was_dead = dead_or_dying(row);
        const bool dies = healthy && health <= 0.0f;
        if (was_at_rest && !was_dead && (!v.at_rest() || dies)) count_vitals_apart(row);
    }
    const entity::Cold* const as_it_was = t.live ? ents_.cold(row) : nullptr;
    const u8 state_before = as_it_was ? as_it_was->state : u8{0};
    const bool was_baby = as_it_was && (as_it_was->monster & cold::kBabyZombie) != 0;
    const bool live = t.live;
    const MonsterTag monster{t.cold.monster,  t.creeper_fuse,   t.creeper_radius, t.affliction_time, t.conversion_time,
                             t.freezing_time, t.frostbite_time, t.anger_end,      t.anger_time,      t.angry_at,
                             t.has_anger_end, t.has_anger_time, t.has_angry_at,   t.lifetime,        was_baby};
    // What a monster's class reads of its tag (Zombie, Creeper, AbstractSkeleton.readAdditionalSaveData), once the
    // entity is what the tag says.
    const auto of_its_class = [&] {
        const u32 type = ents_.type[ents_.by_slot(slot)];
        if (UNLIKELY(type == entity_type::kEnderDragon)) dragon_loaded(ents_.by_slot(slot), t.dragon);
        if (UNLIKELY(entity::is_boat(type))) take_boat_tag(slot, std::move(t.boat));
        if (UNLIKELY(entity::is_cart(type))) take_cart_tag(slot, std::move(t.cart));
        if (UNLIKELY(entity::is_horse(type))) take_horse_tag(slot, std::move(t.horse));
        if (UNLIKELY(entity::is_tamable(type))) tame_loaded(ents_.by_slot(slot));
        const ai::Mind* m = mind_of(slot);
        if (!m) return;
        const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[m->type]].classes;
        if (classes & mobs::kClassMonster) monster_loaded(ents_.by_slot(slot), monster);
        // ("switchToState(..)": "entityData.set(ARMADILLO_STATE, state)", of which it hears - inStateTicks = 0 - where it is
        // another.)
        if (classes & mobs::kClassArmadillo)
            armadillo_loaded(ents_.by_slot(slot), has_scute_time, scute_time,
                             !live || ents_.state(ents_.by_slot(slot)) != state_before);
        if (classes & mobs::kClassPolarBear) anger_loaded(ents_.by_slot(slot), *mind_of(slot), monster);
        if (classes & mobs::kClassIronGolem) anger_loaded(ents_.by_slot(slot), *mind_of(slot), monster);  // (IronGolem's)
        if (classes & mobs::kClassRaider) raider_loaded(ents_.by_slot(slot), t.raider);
        if (classes & mobs::kClassHoglin) hoglin_loaded(ents_.by_slot(slot), time_in_overworld, cannot_be_hunted);
        if (hooks_of(m->type).neutral) anger_loaded(ents_.by_slot(slot), *mind_of(slot), monster);
        if (const auto fn = hooks_of(m->type).loaded; UNLIKELY(fn != nullptr))
            fn(*this, ents_.by_slot(slot), *mind_of(slot), own_tag);
    };
    // "activeEffects.clear()", then each of them put.
    const bool affected = !effects.empty() || ents_.effects.any(slot);
    if (UNLIKELY(t.no_trade)) {
        if (!ents_.cold(row)) draw_trade(row);  // (from a chunk whose bytes say nothing of it: Game::summon draws it else)
        t.cold.villager_profession = ents_.cold(row)->villager_profession;
    }
    if (UNLIKELY(t.live) && t.cold.safe_until != 0) t.cold.safe_until = java_add(t.cold.safe_until, tick_count(row));
    if (!t.has_cold && !healthy && !ents_.cold(row)) {
        if (affected) load_effects(row, std::move(effects));
        of_its_class();
        return;
    }
    const bool worn = std::any_of(std::begin(t.cold.worn), std::end(t.cold.worn), [](const ItemStack& s) { return !s.empty(); });
    if (const entity::Cold* had = ents_.cold(row)) {
        if (t.no_variant) t.cold.variant = had->variant;
        if (t.no_sound) t.cold.sound = had->sound;
        // (A creaking's tag says nothing of what it shows, and takes no home from it.)
        if (UNLIKELY(ents_.type[row] == entity_type::kCreaking)) {
            if (!(t.cold.state & entity::creaking::kHasHome)) std::copy_n(had->home_pos, 3, t.cold.home_pos);
            t.cold.state |= had->state;
        }
        if (UNLIKELY(t.live)) keep_untold(*had, ents_.type[row], t);
    }
    const i32 age_before = age_of(row);  // (nought, of one just made)
    {
        entity::Cold& c = ents_.make_cold(row);
        t.cold.shown = std::move(c.shown);  // (no tag of its own has these: they are its classes' - ClassHooks::loading, loaded)
        t.cold.grows_entered = c.grows_entered;  // (set_age)
        c = std::move(t.cold);
        if (healthy) c.health = health;  // (as it is made: whoever comes to see it is shown it with the entity)
    }
    // (It counts down from its next tick on: handle_portals - of one whose tick comes to that.)
    if (ents_.cold(row)->portal_cooldown > 0 && entity_type::kInfo[ents_.type[row]].handles_portal) watch_portal(row);
    // LivingEntity.readAdditionalSaveData, of one that sleeps: "setSleepingPos(pos); entityData.set(DATA_POSE, Pose.SLEEPING)" -
    // and of one that had ticks before it is put to its bed, or gets up, at once, and not in its first (tick_lying: beds.cpp).
    if (UNLIKELY(ents_.cold(row)->bits & cold::kSleeping)) {
        ents_.set_pose(row, proto::gen::pose::kSleeping);
        ents_.dirty[row] |= 1u << proto::gen::entity_data::living_entity::kSleepingPos;
    }
    // AgeableMob.readAdditionalSaveData: "setAge(...)" - a baby grows up from here on, one that was bred counts
    // down, and one that crosses nought by it has reached a boundary (ageBoundaryReached: a hoglin hits as hard as it is
    // old) - and what a farm animal is one of, to whoever sees it already.
    if (const i32 age = ents_.cold(row)->age; age != 0 || age_before != 0) {
        ents_.make_cold(row).age = age_before;
        set_age(row, age, !had_ticks(slot));
        row = ents_.by_slot(slot);
    }
    const entity::Cold& c = *ents_.cold(row);
    if (c.variant | c.sound | c.wool) {
        const entity::Variants v = entity::variants_of(ents_.type[row]);
        if (c.variant && v.data != entity::kNoData) ents_.dirty[row] |= 1u << v.data;
        if (c.sound && v.sound_data != entity::kNoData) ents_.dirty[row] |= 1u << v.sound_data;
        if (c.wool) ents_.dirty[row] |= 1u << proto::gen::entity_data::sheep::kWool;
    }
    if (ents_.type[row] == entity_type::kSnowGolem && (c.monster & cold::kSheared))
        ents_.dirty[row] |= 1u << proto::gen::entity_data::snow_golem::kPumpkin;
    if (ents_.type[row] == entity_type::kIronGolem && (c.monster & cold::kPlayerCreated))
        ents_.dirty[row] |= 1u << proto::gen::entity_data::iron_golem::kFlags;
    if (entity::is_horse(ents_.type[row])) {  // (what read_horse_tag made of its Cold)
        namespace ed = proto::gen::entity_data;
        const bool llama = entity::is_llama(ents_.type[row]);
        if (c.horse) ents_.dirty[row] |= 1u << ed::abstract_horse::kIdFlags;
        if (c.mount & entity::mount::kChest) ents_.dirty[row] |= 1u << ed::abstract_chested_horse::kIdChest;
        if (c.llama_strength) ents_.dirty[row] |= 1u << ed::llama::kStrength;
        if (c.horse_variant) ents_.dirty[row] |= 1u << (llama ? ed::llama::kVariant : ed::horse::kIdTypeVariant);
    }
    if (entity::is_camel(ents_.type[row])) {
        if (c.last_pose_tick) ents_.dirty[row] |= 1u << proto::gen::entity_data::camel::kLastPoseChangeTick;
        // Camel.readAdditionalSaveData: "if (lastPoseTick < 0L) setPose(Pose.SITTING)" - its first tick is still before it,
        // and it is moved nowhere for the size of that.
        if (c.last_pose_tick < 0) ents_.set_pose(row, proto::gen::pose::kSitting);
    }
    if (c.villager_level) ents_.dirty[row] |= 1u << entity::villager_data_of(ents_.type[row]);
    bucketed_loaded(row);
    if (ents_.type[row] == entity_type::kHoglin && (c.monster & cold::kImmuneToZombification))
        ents_.dirty[row] |= 1u << proto::gen::entity_data::hoglin::kImmuneToZombification;
    if (UNLIKELY(ents_.type[row] == entity_type::kCreaking) && (c.state & entity::creaking::kHasHome)) {
        ents_.dirty[row] |= 1u << proto::gen::entity_data::creaking::kHomePos;
        set_transient(row, {c.home_pos[0], c.home_pos[1], c.home_pos[2]});
    }
    if (ents_.type[row] == entity_type::kGoat) {  // (each of the three that is not as it is made)
        namespace ed = proto::gen::entity_data::goat;
        if (c.state & entity::goat::kScreaming) ents_.dirty[row] |= 1u << ed::kIsScreamingGoat;
        if (c.state & entity::goat::kNoLeftHorn) ents_.dirty[row] |= 1u << ed::kHasLeftHorn;
        if (c.state & entity::goat::kNoRightHorn) ents_.dirty[row] |= 1u << ed::kHasRightHorn;
    }
    // LivingEntity.detectEquipmentUpdates: what it wears, to whoever sees it (nobody yet: it is
    // part of how the entity appears).
    if (worn || tracker_.shown_equipment(row)) {
        equipment_changed(row, tracker_.shown_equipment(row), c.worn);  // (its attributes, as with its first tick)
        tracker_.show_equipment(row, c.worn, out_.data());
    }
    if (affected) load_effects(row, std::move(effects));
    of_its_class();
    if (const u32 its = ents_.by_slot(slot);
        its != kNone && UNLIKELY(ents_.sleeping(its)) && slot < movers_.size() && !movers_[slot].body.first_tick)
        tick_lying(slot, true);
    wake(slot);
}

// What a tag said of something that flies, onto the projectile that was made for it (Projectile,
// ThrowableItemProjectile and AbstractArrow.readAdditionalSaveData).
void Game::apply_shot_tag(u32 slot, EntityTag& t) {
    const u32 row = ents_.by_slot(slot);
    Shot& s = shots_[slot];
    if (UNLIKELY(s.kind == kShotHook)) return;  // (FishingHook.readAdditionalSaveData is empty: a tag's is nobody's)
    // "setOwner(EntityReference.read(input, "Owner"))": who it was known to be of (shot_owner) is asked for no more, if that is
    // another.
    if (s.has_owner && !(t.shot_has_owner && t.shot_owner == s.owner_uuid)) ents_.set_shot_owner(row, 0);
    s.has_owner = t.shot_has_owner, s.owner_uuid = t.shot_owner;
    s.left_owner = t.shot_left_owner, s.has_been_shot = t.shot_has_been_shot;
    shot_owner(slot);  // (found now, if it is here: who comes to see the projectile is told whose it is)
    if (s.kind == kShotBullet) {
        s.target = {t.bullet_target, 0, t.bullet_has_target};
        s.dir = t.bullet_dir, s.steps = t.bullet_steps;
        for (u32 a = 0; a < 3; ++a) s.steer[a] = t.bullet_steer[a];
        t.item = {};
        return;
    }
    if (!has_item(s.kind)) return shot_told(slot, t);
    if (!arrow_kind(s.kind)) {
        // "setItem(input.read("Item", ItemStack.CODEC).orElseGet(() -> new ItemStack(getDefaultItem())))"
        if (!t.item.empty()) ents_.set_thrown_item(row, s.kind == kShotRocket ? t.item : t.item.with_count(1));
        shot_told(slot, t);
        t.item = {};
        return;
    }
    if (!t.item.empty()) ents_.item[row] = std::move(t.item);  // setPickupItemStack: an empty one is the default's
    t.item = {};
    // (Whether it shines is not read again: ThrownTrident.readAdditionalSaveData leaves ID_FOIL as it is - of one that comes back
    // with its chunk, or of a command's, not.)
    if (s.kind == kShotTrident) ents_.set_trident(row, Enchants::loyalty(*this, ents_.item[row], row), ents_.trident_foil(row));
    s.weapon = std::move(t.arrow_weapon);
    s.pickup = static_cast<u8>(t.arrow_pickup);
    s.base_damage = t.arrow_damage;
    shot_told(slot, t);
    s.arrow.life = t.arrow_life, s.arrow.shake = static_cast<u8>(t.arrow_shake);
    s.arrow.in_ground = t.arrow_in_ground;
    s.arrow.has_last_state = t.arrow_has_block, s.arrow.last_state = t.arrow_block;
    ents_.set_arrow_flag(row, entity::shot::kInGround, t.arrow_in_ground);
    ents_.set_arrow_flag(row, entity::shot::kCritical, t.arrow_crit);
}

// What of a projectile no record of it has a place for, and a chunk keeps as a tag (write_shot_told): how many an arrow goes
// through, what is heard where it hits, how long what a spectral one hurt glows, whether a trident has hit; how long a rocket
// has flown and will; how wide a ghast's fireball blows up; whether a wither's skull is a blue one.
void Game::shot_told(u32 slot, const EntityTag& t) {
    Shot& s = shots_[slot];
    s.glow = t.arrow_duration;
    s.explosion_power = t.explosion_power;
    if (s.kind == kShotWitherSkull) ents_.set_dangerous(ents_.by_slot(slot), t.skull_dangerous);
    if (s.kind == kShotRocket) {
        s.life = t.rocket_life, s.lifetime = t.rocket_lifetime;
        ents_.set_arrow_flag(ents_.by_slot(slot), entity::shot::kAtAngle, t.rocket_at_angle);
    }
    if (!arrow_kind(s.kind)) return;
    s.sound = t.arrow_sound;
    s.dealt_damage = t.trident_dealt;
    ents_.set_arrow_pierce(ents_.by_slot(slot), t.arrow_pierce);
}
bool Game::shot_tells(u32 slot) const {
    const Shot& s = shots_[slot];
    return s.glow != kSpectralDuration || s.sound != kNone || s.kind == kShotRocket || s.kind == kShotTrident ||
           s.explosion_power != 1 || (arrow_kind(s.kind) && ents_.arrow_pierce(ents_.by_slot(slot)) != 0) ||
           (s.kind == kShotWitherSkull && ents_.dangerous(ents_.by_slot(slot)));
}
void Game::write_shot_told(u32 slot, nbt::Writer& w) const {
    const Shot& s = shots_[slot];
    if (s.glow != kSpectralDuration) w.put_int("Duration", s.glow);
    if (s.explosion_power != 1) w.put_byte("ExplosionPower", s.explosion_power);
    if (s.kind == kShotWitherSkull && ents_.dangerous(ents_.by_slot(slot))) w.put_byte("dangerous", 1);
    if (s.kind == kShotRocket) {
        w.put_int("Life", s.life), w.put_int("LifeTime", s.lifetime);
        if (ents_.shot_flags[ents_.by_slot(slot)] & entity::shot::kAtAngle) w.put_byte("ShotAtAngle", 1);
    }
    if (!arrow_kind(s.kind)) return;
    if (const i32 pierces = ents_.arrow_pierce(ents_.by_slot(slot))) w.put_byte("PierceLevel", static_cast<i8>(pierces));
    // (Of a trident always: it has another sound of its own until it is in a block, and an arrow's from then on.)
    if (s.sound != kNone || s.kind == kShotTrident)
        w.put_string(
            "SoundEvent",
            proto::gen::static_registry::kSoundEventNames[s.sound == kNone ? u32{proto::gen::sound::kEntityArrowHit} : s.sound]);
    if (s.dealt_damage) w.put_byte("DealtDamage", 1);
}

// SummonCommand.createEntity with a tag: the entity `tag` describes, at this place, looking along
// `yaw` unless the tag says otherwise. kNone, and `why`, where the tag asks for what this server
// cannot do; nothing was made then. `named`: where EntityType.loadEntityRecursive makes the entity (/summon, a
// spawner) it has the tag's `UUID`, if there is one - and a second of a UUID is not added
// (ServerLevel.tryAddFreshEntityWithPassengers): kNone, and `why` is empty. An egg's and a hive's bee have one of their own.
u32 Game::summon(u32 type, double x, double y, double z, nbt::Tag tag, std::string& why, float yaw, bool named) {
    EntityTag read;
    if (!read_entity_tag(type, tag, read, why)) return kNone;
    if (named && read.has_uuid && ents_.find(read.uuid) != kNone) {
        why.clear();
        return kNone;
    }
    return make_tagged(type, x, y, z, std::move(read), yaw, named);
}

// EntityType.loadEntityRecursive and ServerLevel.tryAddFreshEntityWithPassengers: what the tag describes, and who rides it
// ("Passengers"), and who rides those - each where the first is ("e.snapTo(pos.x, pos.y, pos.z, ...)", of every one of them), on
// what it sits on from here on ("passenger.startRiding(entity, true, false)"), and where it sits with that one's first tick. All
// of them or none: one tag that this server cannot do, or a UUID that is loaded already ("anyMatch(isLoaded)"), and nothing is
// made. But for whom vanilla makes nobody of - an `id` there is none of, a monster in peace -, or adds to no level - who has the
// UUID of one that was added just before ("UUID of added entity already exists") -: who is left out with whoever is on it.
u32 Game::summon_with_riders(u32 type, double x, double y, double z, nbt::Tag tag, std::string& why, float yaw) {
    if (LIKELY(tag.get("Passengers").type != nbt::kList)) return summon(type, x, y, z, tag, why, yaw, true);
    constexpr usize kMost = 1024;  // (vanilla has no end of them: a tag as long as a line may be has some thousand)
    struct One {
        u32 type, on;
        EntityTag read;
    };
    struct Next {
        nbt::Tag tag;
        u32 type, on;
    };
    std::vector<One> all;
    std::vector<Next> left{{tag, type, kNone}};
    while (!left.empty()) {
        const Next next = left.back();
        left.pop_back();
        if (all.size() == kMost) {
            LOG_WARN("a tag has more than %zu entities in it, one on the other: the rest of them is not made", kMost);
            break;
        }
        const u32 at = static_cast<u32>(all.size());
        One& one = all.emplace_back(One{next.type, next.on, {}});
        if (!read_entity_tag(next.type, next.tag, one.read, why)) return kNone;
        const auto same = [&](const One& o) { return &o != &one && o.read.has_uuid && o.read.uuid == one.read.uuid; };
        if (one.read.has_uuid && ents_.find(one.read.uuid) != kNone) {
            why.clear();
            return kNone;
        }
        if (one.read.has_uuid && std::any_of(all.begin(), all.end(), same)) {
            all.pop_back();
            continue;
        }
        // "passenger.startRiding(entity, true, false)" is false of what carries nobody (couldAcceptPassenger, canSerialize), and
        // who sits on nothing is not among those that are added with the first of them (getSelfAndPassengers): it is nowhere.
        const nbt::Tag riders = next.tag.get("Passengers");  // childrenListOrEmpty
        if (riders.type != nbt::kList || (gen::riding::kRows[next.type].flags & gen::riding::kCarriesNobody)) continue;
        const usize first = left.size();
        for (const nbt::Tag rider : riders.elements()) {
            const u32 its = entity_type_of(rider.get("id"));
            if (its != world::kNoId && world::summonable(its) && can_spawn(its)) left.push_back({rider, its, at});
        }
        std::reverse(left.begin() + static_cast<std::ptrdiff_t>(first), left.end());  // (the first of them is the next)
    }
    std::vector<entity::Handle> made;
    for (One& one : all) {
        if (ents_.full()) break;
        const u32 slot = make_tagged(one.type, x, y, z, std::move(one.read), made.empty() ? yaw : 0.0f, true);
        made.push_back(ents_.handle(ents_.by_slot(slot)));
        if (one.on == kNone) continue;
        if (const u32 on = ents_.resolve(made[one.on]); on != kNone) start_riding(ents_.by_slot(slot), on, true, false);
    }
    return made.empty() ? kNone : ents_.slot[ents_.resolve(made[0])];
}

// The entity of a tag that has been read, at this place (summon).
u32 Game::make_tagged(u32 type, double x, double y, double z, EntityTag&& read, float yaw, bool named) {
    named = named && read.has_uuid;
    const Uuid its_own = read.uuid;
    u32 slot;
    if (type == entity_type::kItem && !read.item.empty()) {
        const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
        slot = add_item(uuid, yaw, std::move(read.item), x, y, z, 0, 0, 0, 0, 0, 0);
        set_item_state(slot, read.pickup_delay, read.item_age, read.item_health);
    } else if (type == entity_type::kFallingBlock) {
        const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
        // "read("BlockState", BlockState.CODEC).orElse(DEFAULT_BLOCK_STATE)": sand where the tag names no block - and all else it
        // says is read just the same.
        const auto state = read.has_falling ? read.falling : static_cast<world::BlockState>(proto::gen::block::kSand);
        slot = add_falling(uuid, state, x, y, z, read.falling_time, false);
        falling_told(slot, read);
    } else if (type == entity_type::kExperienceOrb) {
        const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
        slot = add_orb(uuid, yaw, x, y, z, 0, 0, 0, read.orb_value, read.orb_count, read.orb_age, read.orb_health);
    } else {
        slot = summon(type, x, y, z, yaw);
        if (type == entity_type::kTnt) ents_.set_fuse(ents_.by_slot(slot), read.fuse);
        if (is_shot(slot)) apply_shot_tag(slot, read);
        // (SummonCommand.createEntity: "e.snapTo(pos.x, pos.y, pos.z, ...)", behind the load. The tag's `block_pos` says
        // nothing.)
        if (UNLIKELY(entity::is_attached(type))) read.hung.has_pos = false;
    }
    if (named) ents_.set_uuid(ents_.by_slot(slot), its_own);
    CloudTag cloud = std::move(read.cloud);
    ItemSpawnerTag item_spawner = std::move(read.item_spawner);
    apply_entity_tag(slot, std::move(read));
    if (is_item_spawner(slot)) load_item_spawner(slot, std::move(item_spawner));
    if (is_cloud(slot)) load_cloud(slot, std::move(cloud));  // (behind it: what a tag said of an entity is its whole Cold)
    return slot;
}

// What a tag said of a falling block beside what it is of and how long it has fallen.
void Game::falling_told(u32 slot, const EntityTag& t) {
    Falling& f = falling_[slot];
    f.drop_item = t.drop_item, f.cancel_drop = t.cancel_drop;
    f.hurts = t.falling_hurts, f.damage_per_distance = t.falling_per_distance, f.damage_max = t.falling_most;
}

// LivingEntity.addAdditionalSaveData: "last_hurt_by_player" and how long it is that player's, "last_hurt_by_mob" and how
// long ago that was, each where it has one - of the second while it counts: whoever writes asks Game::last_hurt_by_mob
// first, which forgets one that has died.
void Game::write_hurt_by(u32 row, nbt::Writer& w) const {
    const u32 slot = ents_.slot[row];
    if (!living(row) || slot >= movers_.size()) return;
    const entity::Vitals& v = movers_[slot].vitals;
    if (v.by_player.some) {
        put_uuid(w, "last_hurt_by_player", v.by_player.id);
        w.put_int("last_hurt_by_player_memory_time", v.by_player_time);
    }
    if (!v.by_mob.some) return;
    const i32 ago = java_sub(tick_count(row), v.by_mob_tick);
    if (ago > 100) return;
    put_uuid(w, "last_hurt_by_mob", v.by_mob.id);
    w.put_int("ticks_since_last_hurt_by_mob", ago);
}

// Entity.load's "Pos": "read("Pos", Vec3.CODEC).orElse(Vec3.ZERO)" - what has no three numbers is (0, 0, 0) - held to
// the world: "Mth.clamp(pos.x, -3.0000512E7, 3.0000512E7)", y to 2.0E7, an infinite one at its edge. `at` is where the tag has
// it, and as it was where the tag has none. False: one of the three is no number, which no clamp makes one ("throw new
// IllegalStateException("Entity has invalid position")") - it is nowhere, and nothing is made.
bool Game::place_in_tag(nbt::Tag tag, double at[3]) {
    const nbt::Tag pos = tag.get("Pos");
    if (!pos) return true;
    double v[3];
    if (!doubles_of(pos, v)) v[0] = v[1] = v[2] = 0.0;
    if (std::isnan(v[0]) || std::isnan(v[1]) || std::isnan(v[2])) return false;
    at[0] = std::clamp(v[0], -3.0000512E7, 3.0000512E7), at[1] = std::clamp(v[1], -2.0E7, 2.0E7);
    at[2] = std::clamp(v[2], -3.0000512E7, 3.0000512E7);
    return true;
}

// TypedEntityData.loadInto(entity), of a mob that was made in this loop and that nobody has been shown yet: what it saves
// (saveWithoutId: every key, as `/data get` shows them) with `over` merged over it (CompoundTag.merge), loaded into it again
// (Entity.load). It is the same entity, so what no save holds is as it was: its id, the tick it was made in, the attributes
// and the modifiers `over` does not name, what its finalizeSpawn did to its navigation - and its UUID, which vanilla puts
// back whatever `over` says of it ("setUUID(uuid)"). `Passengers` is not Entity.load's to read. With nothing in `over` it is
// saved and loaded all the same, and not everything comes back as it was: a camel says that it is tame, and is shown so from
// then on; the tracker of a husk in the dry, or of a skeleton in the warm, counts from -1.
// False, and `why`: `over` asks for what this server cannot do, and the mob is what it was.
bool Game::load_over(u32 slot, nbt::Tag over, std::string& why) {
    const u32 row = ents_.by_slot(slot), type = ents_.type[row];
    base::ByteBuf saved, merged;
    nbt::Doc saved_doc, merged_doc;
    save_entity(row, saved);
    if (saved_doc.parse({saved.data, saved.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
    nbt::Tag tag = saved_doc.root();
    if (over) {
        nbt::Writer(merged).root(nbt::kCompound);
        nbt::merge(tag, over, merged);
        if (merged_doc.parse({merged.data, merged.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        tag = merged_doc.root();
    }
    EntityTag read;
    if (!read_entity_tag(type, tag, read, why)) return false;
    keep_untold_trade(row, read);
    double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    if (!place_in_tag(tag, at)) {
        why = "Entities that are nowhere";
        return false;
    }
    if (at[0] != ents_.x[row] || at[1] != ents_.y[row] || at[2] != ents_.z[row]) {
        if (entity::is_attached(type))
            hung_goes(slot, at[0], at[1], at[2]);
        else if (type == entity_type::kShulker)
            shulker_set_pos(row, at[0], at[1], at[2]);  // (reapplyPosition: the middle of a block's floor)
        else
            snap_mob(row, at[0], at[1], at[2]);
    }
    apply_entity_tag(slot, std::move(read));
    tracker_.created_as_it_is(ents_.by_slot(slot));
    return true;
}

// What a tag said of an entity, as a tag again: the keys read_entity_tag reads of what is cold.
// For the chunk's bytes - and so in no order but this one.
void Game::write_cold_tag(u32 row, nbt::Writer& w) const {
    if (const i32 fire = fire_of(row)) w.put_short("Fire", static_cast<i16>(fire));
    const entity::Cold* c = ents_.cold(row);
    // What its classes keep behind its mind (Animal: "InLove", and "LoveCause" - of a love that is over, too; Chicken:
    // "EggLayTime", which one that is read without it draws).
    if (const i32 love = love_time(row); love != 0) w.put_int("InLove", love);
    if (Uuid cause; love_cause(row, cause)) put_uuid(w, "LoveCause", cause);
    if (const ai::Mind* m = mind_of(ents_.slot[row]); m && (mobs::kMobs[mobs::kMobOf[m->type]].classes & mobs::kClassChicken)) {
        if (chicken_jockey(row)) w.put_byte("IsChickenJockey", 1);
        w.put_int("EggLayTime", egg_time(row));
    }
    write_armadillo_tag(row, w, false);
    write_shulker_tag(row, w, false);
    write_snow_golem_tag(row, w, false);
    write_polar_bear_tag(row, w, false);
    write_iron_golem_tag(row, w, false);
    write_raider_tag(row, w, false);
    write_camel_tag(row, w, false);
    write_hoglin_tag(row, w, false);
    write_goat_tag(row, w, false);
    write_dragon_tag(row, w);
    write_crystal_tag(row, w);
    write_fangs_tag(row, w);
    write_creaking_tag(row, w);
    if (entity::is_boat(ents_.type[row])) write_boat_tag(row, w, false);
    if (entity::is_cart(ents_.type[row])) write_cart_tag(row, w, false);
    if (entity::is_horse(ents_.type[row])) write_horse_tag(row, w, false);
    if (entity::is_tamable(ents_.type[row])) write_tame_tag(row, w, false);
    if (has_brain_tag(row)) write_brain_tag(row, w);
    write_monster_tag(row, w, false);
    write_own_tag(row, w, false);
    write_villager_tag(row, w);
    write_bucketed_tag(row, w, false);
    write_hung_tag(row, w);
    write_hurt_by(row, w);
    if (const u32 slot = ents_.slot[row]; is_shot(slot)) write_shot_told(slot, w);
    if (const entity::Ref* const lit = tnt_lit_.find(ents_.slot[row])) put_uuid(w, "owner", lit->id);
    if (const u32 slot = ents_.slot[row]; ents_.type[row] == entity_type::kFallingBlock && falling_[slot].hurts) {
        w.put_byte("HurtEntities", 1);
        w.put_float("FallHurtAmount", falling_[slot].damage_per_distance);
        w.put_int("FallHurtMax", falling_[slot].damage_max);
    }
    if (const u32 slot = ents_.slot[row]; ents_.type[row] == entity_type::kItem && slot < item_of_slot_.size() &&
                                          item_of_slot_[slot] != kNone && !(item_thrower_[item_of_slot_[slot]] == Uuid{}))
        put_uuid(w, "Thrower", item_thrower_[item_of_slot_[slot]]);
    if (const u32 slot = ents_.slot[row]; is_cloud(slot)) {
        write_cloud_tag(slot, w);
        // (The flag of a record is not believed of a cloud: one that was kept before any had a tick had it because nothing moved
        // it.)
        if (ents_.flags[row] & entity::flag::kNoGravity) w.put_byte("NoGravity", 1);
    }
    if (const u32 slot = ents_.slot[row]; is_item_spawner(slot)) {  // (likewise)
        write_item_spawner_tag(slot, w);
        if (ents_.flags[row] & entity::flag::kNoGravity) w.put_byte("NoGravity", 1);
    }
    if (c && (c->bits & cold::kGlowing)) w.put_byte("Glowing", 1);
    if (c && (c->bits & cold::kInvisible) && !hangs(row)) w.put_byte("Invisible", 1);  // (a frame's: write_hung_tag)
    write_effects_tag(row, w);
    write_leash_tag(row, w);
    Locator::write_icon(*this, row, w);
    const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
    // Its health - also where nothing ever set it, but it may have more or less than its type:
    // read back without one, it would be given all it may have (apply_entity_tag).
    if (info.living && !(c && c->health >= 0.0f) && row >= players_.size() && max_health(row) != type_health(ents_.type[row]))
        w.put_float("Health", type_health(ents_.type[row]));
    if (!c) return;
    if (!c->name.empty()) w.put_raw("CustomName", static_cast<nbt::Type>(c->name[0]), {c->name.data() + 1, c->name.size() - 1});
    if (c->bits & cold::kNameVisible) w.put_byte("CustomNameVisible", 1);
    if (c->bits & cold::kSilent) w.put_byte("Silent", 1);
    if (c->bits & cold::kInvulnerable) w.put_byte("Invulnerable", 1);
    if (c->air != entity::kFullAir) w.put_int("Air", static_cast<i32>(c->air));
    if (c->portal_cooldown) w.put_int("PortalCooldown", c->portal_cooldown);
    if (const i32 left = safe_for(row)) w.put_int("invulnerable_time", left);
    if (c->ticks_frozen) w.put_int("TicksFrozen", c->ticks_frozen);
    if (c->power != 0.1) w.put_double("acceleration_power", c->power);
    if (c->has_taker) put_uuid(w, "Owner", c->taker);  // (an item's; what flies has its owner in its record)
    if (!c->tags.empty()) {
        w.begin_list("Tags", nbt::kString, static_cast<u32>(c->tags.size()));
        for (const std::string& t : c->tags) w.put_string(t);
    }
    if (!c->data.empty()) w.put_raw("data", nbt::kCompound, {c->data.data() + 1, c->data.size() - 1});
    if (info.living && c->health >= 0.0f) w.put_float("Health", c->health);
    if (info.living && c->absorption != 0.0f) w.put_float("AbsorptionAmount", c->absorption);
    if (c->bits & cold::kSleeping) {  // BlockPos.CODEC
        const BlockPos bed = unpack_block_pos(c->sleeping_pos);
        w.put_int_array("sleeping_pos", {{bed.x, bed.y, bed.z}});
    }
    if (std::any_of(std::begin(c->worn), std::end(c->worn), [](const ItemStack& s) { return !s.empty(); })) {
        w.begin_compound("equipment");
        for (u32 slot = 0; slot < equip::kCount; ++slot) {
            if (c->worn[slot].empty()) continue;
            w.begin_compound(kSlotNames[slot]);
            item::stack_to_nbt(c->worn[slot], w);
            w.end_compound();
        }
        w.end_compound();
    }
    if (c->bits & cold::kNoAi) w.put_byte("NoAI", 1);
    if (c->bits & cold::kPersistent) w.put_byte("PersistenceRequired", 1);
    if (info.mob) equipment::write_drop_chances(c->drop_chance, w);
    if (c->bits & cold::kLeftHanded) w.put_byte("LeftHanded", 1);
    if (c->bits & cold::kPickUpLoot) w.put_byte("CanPickUpLoot", 1);
    if (!c->death_table.empty()) w.put_string("DeathLootTable", c->death_table);
    if (c->death_seed) w.put_long("DeathLootTableSeed", c->death_seed);
    if (c->age && info.ageable) w.put_int("Age", age_of(row));  // "if (canBeABaby())"
    if (c->variant | c->sound) {
        const entity::Variants v = entity::variants_of(ents_.type[row]);
        if (c->variant && c->variant <= v.names.size())
            w.put_string(ents_.type[row] == entity_type::kMooshroom ? "Type" : "variant", v.names[c->variant - 1u]);
        if (c->sound && c->sound <= v.sound_names.size()) w.put_string("sound_variant", v.sound_names[c->sound - 1u]);
    }
    if (!c->stew.empty()) item::value_to_nbt(item::component::kSuspiciousStewEffects, c->stew, w, "stew_effects");
    if (c->wool) {
        w.put_byte("Color", static_cast<i8>(c->wool & 15));
        if (c->wool & 16) w.put_byte("Sheared", 1);
    }
    if (c->forced_age) w.put_int("ForcedAge", c->forced_age);
    if (c->bits & cold::kAgeLocked) w.put_byte("AgeLocked", 1);
    if (c->bits & cold::kShowArms) w.put_byte("ShowArms", 1);
    if (c->bits & cold::kNoBasePlate) w.put_byte("NoBasePlate", 1);
    if (c->disabled_slots) w.put_int("DisabledSlots", c->disabled_slots);
    if (c->posed) {
        w.begin_compound("Pose");
        for (u32 i = 0; i < 6; ++i) {
            if (!(c->posed & (1u << i))) continue;
            w.begin_list(kPoseNames[i], nbt::kFloat, 3);
            for (const float f : c->pose[i]) w.put_float(f);
        }
        w.end_compound();
    }
    if (!c->unread.empty())
        w.put_raw({c->unread.data() + 1, c->unread.size() - 2});  // (its entries, without the type and the end)
}

}  // namespace server
