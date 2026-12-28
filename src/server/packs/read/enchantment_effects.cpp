// SPDX-License-Identifier: GPL-3.0-or-later
// `effects` of an enchantment (EnchantmentEffectComponents.CODEC): a map from the name of a component to what that component is -
// a list of effects with what each asks first, a value, a list of sounds, or nothing but that it is there.
//
// What an effect asks (`requirements`: LootItemCondition.CODEC) is read ahead of the registries a `/reload` fills, as a trade is:
// it names no predicate and no number of a file, and asks for nothing its context has not (read/held.hpp;
// LootContextParamSets.ENCHANTED_DAMAGE, ENCHANTED_ITEM, ENCHANTED_LOCATION, ENCHANTED_ENTITY, HIT_BLOCK).
#include <yyjson.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include "item/tool.hpp"
#include "proto/identifier.hpp"
#include "server/packs/enchantment_effects.hpp"
#include "server/packs/json.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/enchantment_effects.hpp"
#include "server/packs/read/held.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/save/particle_tags.hpp"

namespace server::packs {

namespace {

namespace combat = proto::gen::combat;

// What a context has, by the component.
constexpr std::string_view kOfItem[] = {"minecraft:tool", "minecraft:enchantment_level"};
constexpr std::string_view kOfEntity[] = {"minecraft:this_entity", "minecraft:enchantment_level", "minecraft:origin"};
constexpr std::string_view kOfLocation[] = {"minecraft:this_entity", "minecraft:enchantment_level", "minecraft:origin",
                                            "minecraft:enchantment_active"};
constexpr std::string_view kOfBlock[] = {"minecraft:this_entity", "minecraft:enchantment_level", "minecraft:origin",
                                         "minecraft:block_state"};
constexpr std::string_view kOfDamage[] = {"minecraft:this_entity",      "minecraft:enchantment_level",
                                          "minecraft:origin",           "minecraft:damage_source",
                                          "minecraft:attacking_entity", "minecraft:direct_attacking_entity"};

enum class Shape : u8 {
    kValues,      // ConditionalEffect<EnchantmentValueEffect>, a list of them
    kImmunities,  // ConditionalEffect<DamageImmunity>
    kDrops,       // TargetedConditionalEffect.equipmentDropsCodec
    kValue,       // one EnchantmentValueEffect
    kEffects,     // ConditionalEffect<EnchantmentEntityEffect>
    kPlaces,      // ConditionalEffect<EnchantmentLocationBasedEffect>
    kAfterHit,    // TargetedConditionalEffect<EnchantmentEntityEffect>
    kAttributes,
    kCharging,
    kSounds,
    kNothing,  // Unit.CODEC
};
struct Component {
    Shape shape;
    std::span<const std::string_view> context;
};
Component component_of(Does which) {
    switch (which) {
        case combat::kDoesDamageProtection:
        case combat::kDoesDamage:
        case combat::kDoesSmashDamagePerFallenBlock:
        case combat::kDoesKnockback:
        case combat::kDoesArmorEffectiveness: return {Shape::kValues, kOfDamage};
        case combat::kDoesDamageImmunity: return {Shape::kImmunities, kOfDamage};
        case combat::kDoesPostAttack: return {Shape::kAfterHit, kOfDamage};
        case combat::kDoesPostPiercingAttack: return {Shape::kEffects, kOfDamage};
        case combat::kDoesHitBlock: return {Shape::kEffects, kOfBlock};
        case combat::kDoesEquipmentDrops: return {Shape::kDrops, kOfDamage};
        case combat::kDoesLocationChanged: return {Shape::kPlaces, kOfLocation};
        case combat::kDoesTick:
        case combat::kDoesProjectileSpawned: return {Shape::kEffects, kOfEntity};
        case combat::kDoesItemDamage:
        case combat::kDoesAmmoUse:
        case combat::kDoesProjectilePiercing:
        case combat::kDoesBlockExperience:
        case combat::kDoesRepairWithXp: return {Shape::kValues, kOfItem};
        case combat::kDoesProjectileSpread:
        case combat::kDoesProjectileCount:
        case combat::kDoesTridentReturnAcceleration:
        case combat::kDoesFishingTimeReduction:
        case combat::kDoesFishingLuckBonus:
        case combat::kDoesMobExperience: return {Shape::kValues, kOfEntity};
        case combat::kDoesCrossbowChargeTime:
        case combat::kDoesTridentSpinAttackStrength: return {Shape::kValue, {}};
        case combat::kDoesAttributes: return {Shape::kAttributes, {}};
        case combat::kDoesCrossbowChargingSounds: return {Shape::kCharging, {}};
        case combat::kDoesTridentSound: return {Shape::kSounds, {}};
        case combat::kDoesPreventEquipmentDrop:
        case combat::kDoesPreventArmorChange: return {Shape::kNothing, {}};
    }
    return {Shape::kNothing, {}};
}

constexpr std::string_view kOperations[] = {"add_value", "add_multiplied_base", "add_multiplied_total"};
constexpr std::string_view kTargets[] = {"attacker", "damaging_entity", "victim"};

class EffectReader {
  public:
    EffectReader(const Reading& r, Once& out, std::vector<std::string>& functions, std::string& why)
        : r_(r), may_(r.files.may()), sounds_(sounds_of(out)), functions_(functions), why_(why) {}

    bool component(Record& all, Record::Both at, Does which, EnchantmentDoes& out);
    // The list `said` of `all`, a ConditionalEffect each, as the component `which`.
    void effects(Record& all, std::string_view said, Does which, EnchantmentDoes& out);

  private:
    static constexpr u32 kDeepest = 64;
    // Of one enchantment, all that lies in its effects together: a hit goes through them. (Of the jar's none has more than ten.)
    static constexpr u32 kMostParts = 4096;
    static constexpr usize kMostOptions = 1024, kMostOfABlast = 8192;  // bytes of one particle, of all that a blast has

    // One more within another.
    struct Deeper {
        Deeper(EffectReader& of, Record& in, usize bytes) : of_(of) {
            if (++of_.deep_ > kDeepest) in.no("It is nested deeper than this server reads");
            if (++of_.parts_ > kMostParts) in.no("It has more effects than there is room for");
            if (!of_.may_.keep(bytes)) in.no("there is more of it than is kept");
        }
        ~Deeper() { --of_.deep_; }
        Deeper(const Deeper&) = delete;
        Deeper& operator=(const Deeper&) = delete;
        EffectReader& of_;
    };

    LevelValue level(Record& in, std::string_view key) {
        LevelValue out;
        if (!in.has(key)) return in.no("No key " + std::string(key)), out;
        std::string wrong;
        LootReading reading{nullptr, wrong};
        if (!read_level_value(reading, in.tag(), key, out)) in.no(std::move(wrong));
        if (!may_.keep(out.nodes * sizeof out)) in.no("there is more of it than is kept");
        return out;
    }
    // (By their registry's folder; the record has said what is wrong.)
    u32 event(Record& in) { return in.entry_or("trigger_game_event", "game_event", ~0u); }
    template <class T, class F>
    void three(Record& in, std::string_view key, T (&out)[3], F&& number) {  // Vec3.CODEC, Vec3i.CODEC
        const std::vector<Record::Both> all = in.elements(key);
        if (!in.good()) return;
        if (all.size() != 3 || !std::ranges::all_of(all, [](const Record::Both& b) { return yyjson_is_num(b.json); }))
            return void(in.no("Input is not a list of 3 numbers: " + std::string(key)));
        for (usize i = 0; i < 3; ++i) out[i] = number(all[i].json);
    }
    void place(Record& in, std::string_view key, double (&out)[3]) {
        three(in, key, out, [](yyjson_val* v) { return yyjson_get_num(v); });
    }
    void offset(Record& in, i32 (&out)[3]) {
        if (in.has("offset")) three(in, "offset", out, [](yyjson_val* v) { return Record::int_of(v); });
    }
    std::vector<u8> particle(Record& in, std::string_view key) {  // ParticleTypes.CODEC
        Particle out;
        if (!in.has(key)) return in.no("No key " + std::string(key)), out.wire;
        const nbt::Tag tag = in.tag(key);
        const nbt::Tag type = tag.type == nbt::kCompound ? tag.get("type") : nbt::Tag{};
        const std::string name = type.type == nbt::kString ? loot_name(type) : std::string();
        const u32 number = name.empty() ? kNoParticle : find_particle(name);
        std::string wrong = "Unknown registry key in minecraft:particle_type: " + name;
        if (number == kNoParticle || read_particle_options(number, tag, out, wrong) != item::Verdict::kOk)
            in.no(std::string(key) + ": " + wrong);
        // (An item with all its components is one, and it is told whole to everybody near.)
        if (out.wire.size() > kMostOptions) in.no(std::string(key) + ": It has more options than there is room for");
        if (!may_.keep(out.wire.size())) in.no("there is more of it than is kept");
        return std::move(out.wire);
    }

    void requirements(Record& in, std::span<const std::string_view> context, Requirements& out) {
        if (!in.has("requirements")) return;
        const nbt::Tag tag = in.tag("requirements");
        std::string wrong;
        LootReading reading{nullptr, wrong};
        reading.tags = &out.tags;
        if (!read_condition(reading, tag, out.condition.emplace_back())) return void(in.no(std::move(wrong)));
        HeldAgainst held(wrong, context);
        held(out.condition.front());
        if (!held.good()) return void(in.no(std::move(wrong)));
        const std::span<const u8> payload = tag.bytes();
        usize kept = payload.size() * kOfAByte;
        for (const TagRead& t : out.tags) kept += sizeof t + t.members.size() * kOfAMember;
        if (!may_.keep(kept)) in.no("there is more of it than is kept");
        if (out.tags.empty()) return;
        out.said.assign(1, tag.type);
        out.said.insert(out.said.end(), payload.begin(), payload.end());
    }

    void value(Record& in, ValueEffect& out);
    void effect(Record& in, bool of_place, EntityEffect& out);
    void explosion(Record& in, EntityEffect& out);
    void particles(Record& in, EntityEffect& out);
    void replaces(Record& in, bool disk, EntityEffect& out);
    // ConditionalEffect, TargetedConditionalEffect: fn(the record of its `effect`)
    template <class F>
    void conditional(Record& in, std::span<const std::string_view> context, Requirements& needs, F&& fn) {
        in.within("effect", fn);
        if (in.good()) requirements(in, context, needs);
    }

    const Reading& r_;
    Allowance& may_;
    WrittenSounds& sounds_;
    std::vector<std::string>& functions_;
    std::string& why_;
    u32 deep_ = 0, parts_ = 0;
};

// EnchantmentValueEffect.CODEC
void EffectReader::value(Record& in, ValueEffect& out) {
    const Deeper deeper(*this, in, sizeof out);
    using V = ValueEffect;
    static constexpr std::string_view kKinds[] = {"minecraft:add",         "minecraft:all_of",
                                                  "minecraft:multiply",    "minecraft:remove_binomial",
                                                  "minecraft:exponential", "minecraft:set"};
    const std::string type = in.id("type");
    const auto* const kind = std::find(std::begin(kKinds), std::end(kKinds), type);
    if (!in.good()) return;
    if (kind == std::end(kKinds)) return void(in.no("Unknown registry key in minecraft:enchantment_value_effect_type: " + type));
    out.kind = static_cast<V::Kind>(kind - std::begin(kKinds));
    switch (out.kind) {
        case V::kAdd:
        case V::kSet: out.by = level(in, "value"); break;
        case V::kMultiply: out.by = level(in, "factor"); break;
        case V::kRemoveBinomial: out.by = level(in, "chance"); break;
        case V::kExponential: out.by = level(in, "base"), out.exponent = level(in, "exponent"); break;
        case V::kAllOf:
            in.each("effects", [&](Record& one) { value(one, out.terms.emplace_back()); });
            for (const ValueEffect& t : out.terms) out.nodes += t.nodes;
            return;
    }
    out.nodes += out.by.nodes + out.exponent.nodes;
}

// ExplodeEffect.CODEC
void EffectReader::explosion(Record& in, EntityEffect& out) {
    static constexpr std::string_view kInteractions[] = {"none", "block", "mob", "tnt", "trigger"};
    auto e = std::make_shared<Explosion>();
    e->attribute_to_user = in.flag_or("attribute_to_user", false);
    e->damage_type = in.entry_or("damage_type", "damage_type", Numbers::kNone);
    if (in.has("knockback_multiplier")) e->knockback.push_back(level(in, "knockback_multiplier"));
    if (in.has("immune_blocks"))
        e->has_immune = true, e->immune = read_set(r_, in, "immune_blocks", "block", proto::Tags::Use::kAsked);
    if (in.has("offset")) place(in, "offset", e->offset);
    e->radius = level(in, "radius");
    e->create_fire = in.flag_or("create_fire", false);
    e->blocks = static_cast<Explosion::Interaction>(in.one_of("block_interaction", kInteractions));
    if (in.has("small_particle")) e->small_particle = particle(in, "small_particle");
    if (in.has("large_particle")) e->large_particle = particle(in, "large_particle");
    if (in.has("block_particles")) {
        // WeightedList.codec(ExplosionParticleInfo.CODEC), which is a MapCodec: what one is stands beside its weight.
        i64 total = 0;
        in.each("block_particles", [&](Record& one) {
            const i32 weight = one.whole("weight", 0);
            Explosion::Cloud& cloud = e->clouds.emplace_back();
            cloud = {particle(one, "particle"), one.number_or("scaling", 1.0f), one.number_or("speed", 1.0f),
                     static_cast<u32>(weight)};
            if (one.good() && e->clouds.size() > kMostClouds) one.no("It has more particles than there is room for");
            if (one.good() && (total += weight) > INT32_MAX) one.no("Sum of weights must be <= 2147483647");
        });
    }
    usize options = e->small_particle.size() + e->large_particle.size();
    for (const Explosion::Cloud& c : e->clouds) options += c.particle.size();
    if (options > kMostOfABlast) in.no("Its particles have more options than there is room for");
    e->sound = in.has("sound") ? sounds_.of(in, "sound") : combat::kNoSound;
    if (!may_.keep(sizeof *e + e->clouds.size() * sizeof(Explosion::Cloud))) in.no("there is more of it than is kept");
    out.explosion = std::move(e);
}

// SpawnParticlesEffect.CODEC
void EffectReader::particles(Record& in, EntityEffect& out) {
    auto p = std::make_shared<Particles>();
    static constexpr std::string_view kWhere[] = {"entity_position", "in_bounding_box"};
    const auto where = [&](std::string_view key, Particles::Place& to) {
        in.within(key, [&](Record& its) {
            to.in_box = its.one_of("type", kWhere) == 1;
            to.offset = its.number_or("offset", 0.0f), to.scale = its.number_or("scale", 1.0f, kAboveNought);
            if (its.good() && !to.in_box && to.scale != 1.0f) its.no("Cannot scale an entity position coordinate source");
        });
    };
    const auto how = [&](std::string_view key, Particles::Speed& to) {
        in.within(key, [&](Record& its) {
            to.movement_scale = its.number_or("movement_scale", 0.0f);
            to.base = read_float_provider_or_nought(its, "base");
        });
    };
    p->particle = particle(in, "particle");
    where("horizontal_position", p->across), where("vertical_position", p->up);
    how("horizontal_velocity", p->along), how("vertical_velocity", p->rising);
    p->speed = read_float_provider_or_nought(in, "speed");
    if (!may_.keep(sizeof *p)) in.no("there is more of it than is kept");
    out.particles = std::move(p);
}

// ReplaceBlock.CODEC, ReplaceDisk.CODEC
void EffectReader::replaces(Record& in, bool disk, EntityEffect& out) {
    auto made = std::make_shared<Replaces>();
    if (disk) made->radius = level(in, "radius"), made->height = level(in, "height");
    offset(in, out.offset);
    if (in.has("predicate")) read_block_predicate(r_, in, "predicate", why_, made->predicate.emplace_back());
    if (in.good()) read_state_provider(r_, in, "block_state", why_, made->state);
    out.event = static_cast<i32>(event(in));
    if (!may_.keep(sizeof *made)) in.no("there is more of it than is kept");
    out.replaces = std::move(made);
}

// EnchantmentEntityEffect.CODEC, EnchantmentLocationBasedEffect.CODEC (`of_place`)
void EffectReader::effect(Record& in, bool of_place, EntityEffect& out) {
    const Deeper deeper(*this, in, sizeof out);
    using E = EntityEffect;
    static constexpr std::string_view kKinds[] = {"minecraft:all_of",           "minecraft:apply_mob_effect",
                                                  "minecraft:attribute",        "minecraft:change_item_damage",
                                                  "minecraft:damage_entity",    "minecraft:explode",
                                                  "minecraft:ignite",           "minecraft:apply_impulse",
                                                  "minecraft:apply_exhaustion", "minecraft:play_sound",
                                                  "minecraft:replace_block",    "minecraft:replace_disk",
                                                  "minecraft:run_function",     "minecraft:set_block_properties",
                                                  "minecraft:spawn_particles",  "minecraft:summon_entity"};
    static_assert(std::size(kKinds) == E::kSummonEntity + 1);
    const std::string type = in.id("type");
    const auto* const kind = std::find(std::begin(kKinds), std::end(kKinds), type);
    if (!in.good()) return;
    if (kind == std::end(kKinds) || (!of_place && kind - std::begin(kKinds) == E::kAttribute))
        return void(in.no("Unknown registry key in minecraft:enchantment_" + std::string(of_place ? "location_based" : "entity") +
                          "_effect_type: " + type));
    out.kind = static_cast<E::Kind>(kind - std::begin(kKinds));
    const auto values = [&](std::initializer_list<std::string_view> keys) {
        for (const std::string_view key : keys) out.values.push_back(level(in, key));
    };
    switch (out.kind) {
        case E::kAllOf: in.each("effects", [&](Record& one) { effect(one, of_place, out.terms.emplace_back()); }); break;
        case E::kApplyMobEffect:
            out.set = read_set(r_, in, "to_apply", "mob_effect", proto::Tags::Use::kWalked);
            values({"min_duration", "max_duration", "min_amplifier", "max_amplifier"});
            break;
        case E::kAttribute:
            out.id = in.id("id");
            out.attribute = static_cast<u16>(in.entry("attribute", "attribute"));
            values({"amount"});
            out.operation = static_cast<u8>(in.one_of("operation", kOperations));
            if (!may_.keep(out.id.size())) in.no("there is more of it than is kept");
            break;
        case E::kChangeItemDamage:
        case E::kApplyExhaustion: values({"amount"}); break;
        case E::kDamageEntity:
            values({"min_damage", "max_damage"});
            out.damage_type = in.entry("damage_type", "damage_type");
            break;
        case E::kExplode: explosion(in, out); break;
        case E::kIgnite: values({"duration"}); break;
        case E::kApplyImpulse:
            place(in, "direction", out.direction), place(in, "coordinate_scale", out.scale);
            values({"magnitude"});
            break;
        case E::kPlaySound: {
            // ExtraCodecs.compactListCodec(SoundEvent.CODEC, SoundEvent.CODEC.sizeLimitedListOf(255)): one, or a list of them
            constexpr usize kMostSounds = 255;
            if (yyjson_val* const said = in.json("sound"); said && yyjson_is_arr(said)) {
                for (const Record::Both& one : in.elements("sound")) {
                    if (!in.good()) break;
                    out.sounds.push_back(sounds_.of(in, one));
                }
                if (in.good() && out.sounds.size() > kMostSounds) in.no("List is too long: sound");
            } else {
                out.sounds.push_back(sounds_.of(in, "sound"));
            }
            out.volume = read_float_provider(in, "volume", 1.0E-5f, 10.0f);
            out.pitch = read_float_provider(in, "pitch", 1.0E-5f, 2.0f);
            break;
        }
        case E::kReplaceBlock: replaces(in, false, out); break;
        case E::kReplaceDisk: replaces(in, true, out); break;
        case E::kRunFunction: {
            const std::string id = in.id("function");
            const auto at = std::ranges::find(functions_, id);
            out.function = static_cast<u32>(at - functions_.begin());
            if (at == functions_.end()) functions_.push_back(id);
            if (!may_.keep(id.size() + sizeof id) || !may_.step(functions_.size())) in.no("there is more of it than is kept");
            break;
        }
        case E::kSetBlockProperties: {
            offset(in, out.offset);
            out.event = static_cast<i32>(event(in));
            for (const auto& [name, value] : in.members("properties")) {
                if (!yyjson_is_str(value.json)) return void(in.no("Not a string: " + std::string(name)));
                out.properties.emplace_back(name, text_of(value.json));
            }
            if (!may_.keep(out.properties.size() * 2 * sizeof(std::string))) in.no("there is more of it than is kept");
            break;
        }
        case E::kSpawnParticles: particles(in, out); break;
        case E::kSummonEntity:
            out.set = read_set(r_, in, "entity", "entity_type", proto::Tags::Use::kWalked);
            out.join_team = in.flag_or("join_team", false);
            break;
    }
}

void EffectReader::effects(Record& all, std::string_view said, Does which, EnchantmentDoes& out) {
    const Component is = component_of(which);
    auto& list = out.effects.emplace_back(which, std::vector<ConditionalEffect>{}).second;
    std::map<std::vector<u8>, u16> written;  // what each says, and which was the first to say so
    all.each(said, [&](Record& one) {
        const u16 number = static_cast<u16>(list.size());  // (there are kMostParts at the most)
        ConditionalEffect& e = list.emplace_back();
        if (is.shape == Shape::kAfterHit)
            e.enchanted = static_cast<Target>(one.one_of("enchanted", kTargets)),
            e.affected = static_cast<Target>(one.one_of("affected", kTargets));
        conditional(one, is.context, e.needs, [&](Record& its) { effect(its, is.shape == Shape::kPlaces, e.effect); });
        const std::span<const u8> payload = one.tag("effect") ? one.tag("effect").bytes() : std::span<const u8>{};
        e.same_as =
            is.shape == Shape::kPlaces ? written.try_emplace({payload.begin(), payload.end()}, number).first->second : number;
    });
}

bool EffectReader::component(Record& all, Record::Both at, Does which, EnchantmentDoes& out) {
    const Component is = component_of(which);
    // A list is a field of the record of all components: read as one of a record of its own.
    const std::string key = std::string(combat::kDoesNames[which]);
    const std::string_view name = all.has(key) ? std::string_view(key) : std::string_view();
    const std::string full = "minecraft:" + key;
    const std::string_view said = name.empty() ? std::string_view(full) : name;
    out.has |= does_bit(which);
    switch (is.shape) {
        case Shape::kNothing:
            if (!Record::is_record(at.json)) all.no("Not a JSON object: " + key);
            break;
        case Shape::kValues:
        case Shape::kImmunities:
        case Shape::kDrops: {
            auto& list = out.values.emplace_back(which, std::vector<ConditionalValue>{}).second;
            all.each(said, [&](Record& one) {
                ConditionalValue& v = list.emplace_back();
                if (is.shape == Shape::kDrops)
                    v.enchanted =
                        one.one_of("enchanted", std::array{kTargets[0], kTargets[2]}) == 0 ? Target::kAttacker : Target::kVictim;
                conditional(one, is.context, v.needs, [&](Record& its) {
                    if (is.shape != Shape::kImmunities) value(its, v.effect);
                });
            });
            break;
        }
        case Shape::kValue: {
            auto& list = out.values.emplace_back(which, std::vector<ConditionalValue>(1)).second;
            all.within(said, [&](Record& its) { value(its, list.front().effect); });
            break;
        }
        case Shape::kEffects:
        case Shape::kPlaces:
        case Shape::kAfterHit: effects(all, said, which, out); break;
        case Shape::kAttributes:
            all.each(said, [&](Record& one) {
                GivenAttribute& g = out.attributes.emplace_back();
                const Deeper deeper(*this, one, sizeof g);
                g.id = one.id("id");
                g.attribute = static_cast<u8>(one.entry("attribute", "attribute"));
                g.amount = level(one, "amount");
                g.operation = static_cast<u8>(one.one_of("operation", kOperations));
                if (!may_.keep(g.id.size())) one.no("there is more of it than is kept");
            });
            break;
        case Shape::kCharging:
            all.each(said, [&](Record& one) {
                const Deeper deeper(*this, one, sizeof(ChargingSounds));
                const auto sound = [&](std::string_view of) { return one.has(of) ? sounds_.of(one, of) : combat::kNoSound; };
                out.charging.push_back({sound("start"), sound("mid"), sound("end")});
            });
            break;
        case Shape::kSounds:
            for (const Record::Both& one : all.elements(said)) {
                const Deeper deeper(*this, all, sizeof(u16));
                if (!all.good()) break;
                out.trident.push_back(sounds_.of(all, one));
            }
            break;
    }
    return all.good();
}

}  // namespace

std::shared_ptr<const EnchantmentDoes> read_enchantment_effects(const Reading& r, Record& its, bool own, Once& out,
                                                                std::vector<std::string>& functions, std::string& why) {
    if (!its.has("effects")) return nullptr;
    auto made = std::make_shared<EnchantmentDoes>();
    made->of_the_jar = own;
    EffectReader reader(r, out, functions, why);
    if (!r.files.may().keep(sizeof *made)) its.no("there is more of it than is kept");
    // (Asked for whole ahead of its parts: so a client is told of it as it stands.)
    const std::vector<std::pair<std::string_view, Record::Both>> all = its.members("effects");
    its.within("effects", [&](Record& components) {
        for (const auto& [name, value] : all) {
            const std::string_view plain = name.starts_with("minecraft:") ? name.substr(10) : name;
            const auto* const which = std::ranges::find(combat::kDoesNames, plain);
            if (which == std::end(combat::kDoesNames))
                return void(
                    components.no("Unknown registry key in minecraft:enchantment_effect_component_type: " + std::string(name)));
            const Does does = static_cast<Does>(which - std::begin(combat::kDoesNames));
            if (made->has & does_bit(does)) return void(components.no("Duplicate entry for key: " + std::string(plain)));
            if (!reader.component(components, value, does, *made)) return;
        }
    });
    return its.good() ? made : nullptr;
}

std::shared_ptr<const EnchantmentDoes> read_location_effects(const Reading& r, Record& its, bool own, Once& out,
                                                             std::vector<std::string>& functions, std::string& why) {
    constexpr std::string_view kField = "location_based_effects";
    if (!its.has(kField)) return nullptr;
    auto made = std::make_shared<EnchantmentDoes>();
    made->of_the_jar = own, made->has = does_bit(combat::kDoesLocationChanged);
    if (!r.files.may().keep(sizeof *made)) its.no("there is more of it than is kept");
    EffectReader(r, out, functions, why).effects(its, kField, combat::kDoesLocationChanged, *made);
    return its.good() && !made->effects.front().second.empty() ? made : nullptr;
}

}  // namespace server::packs
