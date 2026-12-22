// SPDX-License-Identifier: GPL-3.0-or-later
// finalizeSpawn of the mobs structures place (26.3: Mob, AgeableMob, Zombie, ZombieVillager, Drowned, Cat, Cow, Pig,
// Sheep, Horse and AbstractHorse, Camel, Hoglin, Piglin, PiglinBrute, Raider, Vindicator, ZombieNautilus and
// AbstractNautilus), as the entries of the mob's tag it comes to - see mobs.hpp.
//
// Not here, and counted where it would be (Region::note_unported_shapes): the chicken a baby zombie villager or a baby
// drowned may come riding - one of either in four hundred.
#include "worldgen/mobs.hpp"

#include "entity/variants.hpp"
#include "nbt/ops.hpp"
#include "proto/gen/current.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

namespace {

namespace attr = proto::gen::attribute;
namespace et = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace reg = proto::reg;
namespace st = proto::gen::worldgen::structure;

static_assert(st::kVillageCatVariants == reg::cat_variant::kCount);  // (so that what is drawn is the variant's id)
static_assert(st::kCatSoundVariants == reg::cat_sound_variant::kCount);
static_assert(st::kCowSoundVariants == reg::cow_sound_variant::kCount);
static_assert(st::kPigSoundVariants == reg::pig_sound_variant::kCount);

constexpr i32 kBabyAge = -24000;  // AgeableMob.BABY_START_AGE

bool in_biomes(const u64 (&biomes)[2], u32 biome) { return biome < 128 && (biomes[biome >> 6] >> (biome & 63) & 1); }

// One mob on its way through finalizeSpawn: what is drawn for it, and the entries of its tag that come of that.
class Finalizing {
  public:
    Finalizing(Region& region, u32 type, Region::Pos at, const SpawnedBy& by)
        : region_(region), source_(region.random()), type_(type), at_(at), by_(by), over_(over_bytes_) {
        over_.root(nbt::kCompound);
    }

    // The class's finalizeSpawn - which has Mob's in it, before its own draws or behind them. False: a type that is not
    // written here (and nothing was drawn).
    bool run() {
        switch (type_) {
            // Their classes add nothing to Mob's that draws or that a tag says. (AgeableMob draws for a baby from the
            // second of a group on: each mob of a structure is the first of a group of its own. A villager of a template
            // says which kind it is: finalizeVillagerType leaves it at that. Camel.finalizeSpawn has it stand since 53 ticks
            // before now, so that it is done getting up: one that says nothing stands since tick nought, and is so too.)
            case et::kAllay:
            case et::kCamel:
            case et::kElderGuardian:
            case et::kIronGolem:
            case et::kVillager: mob(); return true;
            case et::kCat: cat(); return true;
            case et::kCow:
                farm_animal(reg::cow_variant::kNames, reg::cow_sound_variant::kNames);
                mob();
                return true;
            case et::kPig:
                farm_animal(reg::pig_variant::kNames, reg::pig_sound_variant::kNames);
                mob();
                return true;
            case et::kSheep:
                sheep();
                mob();
                return true;
            case et::kHorse:
                horse();
                mob();
                return true;
            case et::kHoglin:
                // Hoglin.finalizeSpawn: "if (level.getRandom().nextFloat() < 0.2f) setBaby(true)"
                if (source_.next_float() < 0.2f) over_.put_int("Age", kBabyAge);
                mob();
                return true;
            case et::kPiglin:
                piglin();
                mob();
                return true;
            case et::kPiglinBrute:
                piglin_brute();
                mob();
                return true;
            case et::kZombieVillager: zombie([this] { arm_zombie(); }); return true;
            case et::kDrowned:
                zombie([this] { arm_drowned(); });
                drowned();
                return true;
            case et::kZombieNautilus:
                nautilus();
                mob();
                return true;
            // Raider.finalizeSpawn: "setCanJoinRaid(!is(EntityTypes.WITCH) || spawnReason != NATURAL)". Whether it leads a
            // patrol is not asked of one that a structure made (PatrollingMonster.finalizeSpawn).
            case et::kEvoker:
            case et::kWitch:
                over_.put_byte("CanJoinRaid", 1);
                mob();
                return true;
            case et::kVindicator:
                over_.put_byte("CanJoinRaid", 1);
                mob();
                hold("mainhand", "minecraft:iron_axe");  // Vindicator.populateDefaultEquipmentSlots
                enchant();
                return true;
            default: return false;
        }
    }

    // Drowned.finalizeSpawn: does it come riding a zombie nautilus?
    bool mounted() const { return mounted_; }

    // What the chunk keeps of the mob: `tag` with all of that put over it, one nameless compound.
    void write(std::span<const u8> tag, base::ByteBuf& out) {
        nbt::Doc of_tag, of_over;
        const bool read = of_tag.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
        DCHECK(read);
        if (read) write_attributes(of_tag.root().get("attributes"));
        if (worn_count_) {  // EntityEquipment.CODEC: the stacks by the names of their slots
            over_.begin_compound("equipment");
            for (u32 i = 0; i < worn_count_; ++i) {
                over_.begin_compound(worn_[i].slot);
                over_.put_string("id", worn_[i].item);
                over_.put_int("count", 1);
                over_.end_compound();
            }
            over_.end_compound();
        }
        over_.end_compound();
        nbt::Writer(out).root(nbt::kCompound);
        if (read && of_over.parse({over_bytes_.data, over_bytes_.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            nbt::merge(of_tag.root(), of_over.root(), out);
        else
            out.append(tag.data() + 1, tag.size() - 1);  // (neither can be: both were written here)
    }

  private:
    // An AttributeInstance the mob's finalizeSpawn changed: its base, or a permanent modifier it was given.
    struct Changed {
        u8 attribute;
        bool based;
        double base;
        std::string_view modifier;  // its id; empty: none
        double amount;
        u8 operation;
    };
    struct Worn {
        std::string_view slot, item;
    };

    void set_base(u32 attribute, double base) { change({static_cast<u8>(attribute), true, base, {}, 0.0, 0}); }
    void give(u32 attribute, std::string_view modifier, double amount, u32 operation) {
        change({static_cast<u8>(attribute), false, 0.0, modifier, amount, static_cast<u8>(operation)});
    }
    void change(const Changed& c) {
        DCHECK(changed_count_ < std::size(changed_));
        changed_[changed_count_++] = c;
    }
    void hold(std::string_view slot, std::string_view item) {  // Mob.setItemSlot, of one of an item
        DCHECK(worn_count_ < std::size(worn_));
        worn_[worn_count_++] = {slot, item};
    }
    // Mob.enchantSpawnedEquipment, of a slot that holds something: a draw against a chance that goes by how hard the place
    // is, and is none.
    void enchant() { source_.next_float(); }

    // Mob.finalizeSpawn: how much further than its kind it follows (RandomSource.triangle: two doubles), and whether it is
    // left-handed.
    void mob() {
        if (!by_.has_bonus) {
            const double amount = source_.triangle(0.0, 0.11485000000000001);
            give(attr::kFollowRange, attr::kRandomSpawnBonus, amount, attr::kAddMultipliedBase);
        }
        over_.put_byte("LeftHanded", source_.next_float() < 0.05f ? 1 : 0);
    }

    // Cat.finalizeSpawn: Mob's first, then which cat it is (VariantUtils.selectVariantToSpawn: of those whose conditions
    // hold where it stands, the ones that come first) and how it sounds.
    void cat() {
        mob();
        const u32 variant = by_.in_hut ? st::kHutCats[source_.next_int(st::kHutCatVariants)]
                                       : static_cast<u32>(source_.next_int(st::kVillageCatVariants));
        over_.put_string("variant", reg::cat_variant::kNames[variant]);
        over_.put_string("sound_variant", reg::cat_sound_variant::kNames[source_.next_int(st::kCatSoundVariants)]);
    }

    // The climate a farm animal is of where the mob stands (mobs::kClimate, by the biome of the block it is in).
    u32 climate() const {
        const u32 biome = region_.biome(at_.x, at_.y, at_.z);
        return biome < std::size(mobs::kClimate) ? mobs::kClimate[biome] : mobs::kTemperate;
    }

    // Cow.finalizeSpawn, Pig.finalizeSpawn: the one variant of the biome, drawn among one; a sound variant.
    void farm_animal(std::span<const std::string_view> variants, std::span<const std::string_view> sounds) {
        source_.next_int(1);
        over_.put_string("variant", variants[mobs::kVariantOf[climate()]]);
        over_.put_string("sound_variant", sounds[static_cast<u32>(source_.next_int(static_cast<i32>(sounds.size())))]);
    }

    // Sheep.finalizeSpawn: "setColor(getRandomSheepColor(level, blockPosition()))"
    void sheep() {
        const u8 color = entity::sheep_color(climate(), [this](i32 bound) { return source_.next_int(bound); });
        over_.put_byte("Color", static_cast<i8>(color));
    }

    // Horse.finalizeSpawn: one of seven coats and of five markings; then AbstractHorse's, randomizeAttributes: its health
    // (15 and two dice), how fast it is and how high it jumps (three doubles each).
    void horse() {
        const i32 coat = source_.next_int(7);
        const i32 markings = source_.next_int(5);
        over_.put_int("Variant", (coat & 255) | (markings << 8 & 65280));  // Horse.setVariantAndMarkings
        float health = 15.0f;
        health += static_cast<float>(source_.next_int(8));
        health += static_cast<float>(source_.next_int(9));
        set_base(attr::kMaxHealth, static_cast<double>(health));
        double speed = 0.44999998807907104;
        for (int i = 0; i < 3; ++i) speed += source_.next_double() * 0.3;
        set_base(attr::kMovementSpeed, speed * 0.25);
        double jump = 0.4000000059604645;
        for (int i = 0; i < 3; ++i) jump += source_.next_double() * 0.2;
        set_base(attr::kJumpStrength, jump);
    }

    // Piglin.finalizeSpawn, of one that a structure makes: grown, and with whatever its template gave it to hold
    // (gen_templates.py looks) - how long until it hunts (PiglinAi.initMemories: HUNTED_RECENTLY for thirty seconds to two
    // minutes), a piece of golden armour one time in ten for each of four, and the chance that what it holds and wears is
    // enchanted.
    void piglin() {
        const i64 hunts_in = 600 + source_.next_int(1801);
        over_.begin_compound("Brain");
        over_.begin_compound("memories");
        over_.begin_compound("minecraft:hunted_recently");
        over_.put_byte("value", 1);
        over_.put_long("ttl", hunts_in);
        over_.end_compound();
        over_.end_compound();
        over_.end_compound();
        static constexpr Worn kGolden[4] = {{"head", "minecraft:golden_helmet"},
                                            {"chest", "minecraft:golden_chestplate"},
                                            {"legs", "minecraft:golden_leggings"},
                                            {"feet", "minecraft:golden_boots"}};
        for (const Worn& piece : kGolden)
            if (source_.next_float() < 0.1f) hold(piece.slot, piece.item);
        for (u32 i = 0; i < 1 + worn_count_; ++i) enchant();
    }

    // PiglinBrute.finalizeSpawn: the place it keeps to (PiglinBruteAi.initMemories: HOME), and its axe. Nothing is drawn.
    void piglin_brute() {
        over_.begin_compound("Brain");
        over_.begin_compound("memories");
        over_.begin_compound("minecraft:home");
        over_.begin_compound("value");  // GlobalPos.CODEC
        over_.put_string("dimension", region_.world().preset().dimension);
        const i32 pos[3] = {at_.x, at_.y, at_.z};
        over_.put_int_array("pos", pos);
        over_.end_compound();
        over_.end_compound();
        over_.end_compound();
        over_.end_compound();
        hold("mainhand", "minecraft:golden_axe");
    }

    // Zombie.finalizeSpawn: Mob's; whether it picks things up - which goes by how hard the place is: it does not, whatever
    // its template says -; whether it is a baby, which may come riding a chicken; whether it breaks doors, as the first; what
    // `arm` has it hold; and its attributes.
    template <class Arm>
    void zombie(Arm&& arm) {
        mob();
        source_.next_float();
        over_.put_byte("CanPickUpLoot", 0);
        baby_ = source_.next_float() < 0.05f;  // Zombie.getSpawnAsBabyOdds
        if (baby_) {
            over_.put_byte("IsBaby", 1);
            // On a chicken that is near - none is, in a chunk in the making -, or on a new one, which is not made.
            if (!(static_cast<double>(source_.next_float()) < 0.05) && static_cast<double>(source_.next_float()) < 0.05) {
                trace_unported("a chicken jockey (by its type)", type_);
                region_.note_unported_shapes(1);
            }
        }
        source_.next_float();
        over_.put_byte("CanBreakDoors", 0);
        arm();
        // Zombie.handleAttributes, of the zombie's own source: how readily it calls others, and how firmly it stands.
        // (Its follow range and whether it leads go by how hard the place is.)
        LegacyRandom own(position_seed(at_.x, at_.y, at_.z));
        set_base(attr::kSpawnReinforcements, own.next_double() * 0.10000000149011612);
        give(attr::kKnockbackResistance, attr::kRandomSpawnBonus, own.next_double() * 0.05000000074505806, attr::kAddValue);
    }

    // Zombie.populateDefaultEquipmentSlots: no armour (Mob's: a draw against nought), a weapon once in a hundred - and then the
    // chance that it is enchanted.
    void arm_zombie() {
        source_.next_float();
        if (!(source_.next_float() < 0.01f)) return;
        const i32 which = source_.next_int(6);
        hold("mainhand", which == 0 ? "minecraft:iron_sword" : which == 1 ? "minecraft:iron_spear" : "minecraft:iron_shovel");
        enchant();
    }

    // Drowned.populateDefaultEquipmentSlots, and the chance that what it holds is enchanted.
    void arm_drowned() {
        if (!(static_cast<double>(source_.next_float()) > 0.9)) return;
        trident_ = source_.next_int(16) < 10;
        hold("mainhand", trident_ ? "minecraft:trident" : "minecraft:fishing_rod");
        enchant();
    }

    // Drowned.finalizeSpawn, behind Zombie's: a nautilus shell in the other hand, which it is sure to leave
    // (setGuaranteedDrop: DropChances' 2), and - where drowned are rare, of one that is grown and has a trident - whether it
    // comes riding.
    void drowned() {
        if (source_.next_float() < 0.03f) {
            hold("offhand", "minecraft:nautilus_shell");
            over_.begin_compound("drop_chances");
            over_.put_float("offhand", 2.0f);
            over_.end_compound();
        }
        mounted_ = trident_ && source_.next_float() < 0.5f && !baby_ &&
                   !in_biomes(st::kMoreFrequentDrowned, region_.biome(at_.x, at_.y, at_.z));
    }

    // ZombieNautilus.finalizeSpawn: its variant, one of one; then AbstractNautilus's: how long until it attacks
    // (NautilusAi.initMemories: two to three minutes).
    void nautilus() {
        source_.next_int(1);
        const bool coral = in_biomes(st::kCoralNautilus, region_.biome(at_.x, at_.y, at_.z));
        over_.put_string("variant", reg::zombie_nautilus_variant::kNames[coral ? reg::zombie_nautilus_variant::kWarm
                                                                               : reg::zombie_nautilus_variant::kTemperate]);
        over_.begin_compound("Brain");
        over_.begin_compound("memories");
        over_.begin_compound("minecraft:attack_target_cooldown");
        over_.put_int("value", 2400 + source_.next_int(1201));
        over_.end_compound();
        over_.end_compound();
        over_.end_compound();
    }

    // AttributeMap.pack, where finalizeSpawn changed any: `given`, the template's list, with those changed in it, and behind
    // it the ones it does not name - each with its type's base, where that is not what was set.
    void write_attributes(nbt::Tag given) {
        if (!changed_count_) return;
        const bool list = given.type == nbt::kList;
        u32 count = changed_count_, left = 0;  // `left`: a bit a change that the list does not name
        for (u32 i = 0; i < changed_count_; ++i) left |= 1u << i;
        const auto change_of = [&](nbt::Tag entry) -> u32 {
            const nbt::Tag id = entry.get("id");
            for (u32 i = 0; i < changed_count_; ++i)
                if (id.type == nbt::kString && id.str() == attr::kInfo[changed_[i].attribute].name) return i;
            return changed_count_;
        };
        if (list)
            for (const nbt::Tag e : given.elements()) count += change_of(e) == changed_count_;
        over_.begin_list("attributes", nbt::kCompound, count);
        if (list) {
            for (const nbt::Tag e : given.elements()) {
                const u32 i = change_of(e);
                if (i == changed_count_) {
                    over_.put_raw(e.bytes());
                } else if (left >> i & 1) {
                    write_attribute(changed_[i], e);
                    left &= ~(1u << i);
                }
            }
        }
        for (u32 i = 0; i < changed_count_; ++i)
            if (left >> i & 1) write_attribute(changed_[i], {});
    }

    // AttributeInstance.Packed: {id, base, modifiers}.
    void write_attribute(const Changed& c, nbt::Tag given) {
        over_.put_string("id", attr::kInfo[c.attribute].name);
        const nbt::Tag base = given.get("base"), modifiers = given.get("modifiers");
        over_.put_double("base", c.based          ? c.base
                                 : base.numeric() ? base.as_double()
                                                  : attr::kBase[attr::kSupplierOf[type_]][c.attribute]);
        const auto stays = [&](nbt::Tag m) {  // (addOrReplacePermanentModifier: the one of that id gives way)
            const nbt::Tag id = m.get("id");
            return !(id.type == nbt::kString && id.str() == c.modifier);
        };
        u32 count = c.modifier.empty() ? 0 : 1;
        if (modifiers.type == nbt::kList)
            for (const nbt::Tag m : modifiers.elements()) count += stays(m);
        if (count) {
            over_.begin_list("modifiers", nbt::kCompound, count);
            if (modifiers.type == nbt::kList)
                for (const nbt::Tag m : modifiers.elements())
                    if (stays(m)) over_.put_raw(m.bytes());
            if (!c.modifier.empty()) {
                over_.put_string("id", c.modifier);
                over_.put_double("amount", c.amount);
                over_.put_string("operation", attr::kOperationNames[c.operation]);
                over_.end_compound();
            }
        }
        over_.end_compound();
    }

    Region& region_;
    WorldRandom& source_;  // "level.getRandom()": the region's
    const u32 type_;
    const Region::Pos at_;
    const SpawnedBy by_;
    base::ByteBuf over_bytes_;
    nbt::Writer over_;
    Changed changed_[4];
    Worn worn_[5];
    u32 changed_count_ = 0, worn_count_ = 0;
    bool baby_ = false, trident_ = false, mounted_ = false;
};

// Entity.save of one a piece has made and put in the middle of a block, looking nowhere: what it is, where, and that it
// stays (setPersistenceRequired). Its compound is left open.
void begin_mob(nbt::Writer& w, u32 type, Region::Pos at) {
    w.put_string("id", world::entity_type_name(type));
    w.begin_list("Pos", nbt::kDouble, 3);
    w.put_double(static_cast<double>(at.x) + 0.5);
    w.put_double(static_cast<double>(at.y));
    w.put_double(static_cast<double>(at.z) + 0.5);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(0.0f);
    w.put_float(0.0f);
    w.put_byte("PersistenceRequired", 1);
}

}  // namespace

bool add_spawned(Region& region, u32 type, std::span<const u8> tag, Region::Pos at, const SpawnedBy& by) {
    if (!et::kInfo[type].mob) {
        region.add_entity(at.x, at.z, tag);
        return true;
    }
    Finalizing mob(region, type, at, by);
    if (!mob.run()) {
        region.add_entity(at.x, at.z, tag);
        return false;
    }
    base::ByteBuf made;
    mob.write(tag, made);
    if (!mob.mounted()) {
        region.add_entity(at.x, at.z, {made.data, made.len});
        return true;
    }
    // Drowned.finalizeSpawn: the nautilus is made where the drowned is, finalized, ridden, and added - with its rider,
    // whom the chunk is not given again (ProtoChunk.addEntity: not one that is a passenger).
    base::ByteBuf mount, with_rider;
    nbt::Writer w(mount);
    w.root(nbt::kCompound);
    begin_mob(w, et::kZombieNautilus, at);
    w.begin_list("Passengers", nbt::kCompound, 1);
    w.put_raw({made.data + 1, made.len - 1});
    w.end_compound();
    Finalizing nautilus(region, et::kZombieNautilus, at, {});
    nautilus.run();
    nautilus.write({mount.data, mount.len}, with_rider);
    region.add_entity(at.x, at.z, {with_rider.data, with_rider.len});
    return true;
}

void add_mob(Region& region, u32 type, Region::Pos at, const SpawnedBy& by) {
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    begin_mob(w, type, at);
    w.end_compound();
    if (!add_spawned(region, type, {tag.data, tag.len}, at, by)) {
        trace_unported("finalizeSpawn of the entity (by its type)", type);
        region.note_unported_shapes(1);
    }
}

}  // namespace worldgen
