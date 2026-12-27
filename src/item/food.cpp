// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/food.hpp"

#include <algorithm>
#include <vector>

#include "item/codec.hpp"
#include "item/components.hpp"
#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"
#include "proto/varint.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace item {

namespace gf = proto::gen::food;
namespace component = proto::gen::component;

static_assert(gf::kApplyEffects == consume_effect::kApplyEffects && gf::kRemoveEffects == consume_effect::kRemoveEffects &&
              gf::kClearAllEffects == consume_effect::kClearAllEffects &&
              gf::kTeleportRandomly == consume_effect::kTeleportRandomly && gf::kPlaySound == consume_effect::kPlaySound);

namespace {

// A MobEffectInstance as a patch keeps it: what lay under it is not kept.
EffectInstance read_instance(proto::Reader& r) {
    EffectInstance e{};
    e.effect = static_cast<u8>(r.varint());
    e.amplifier = static_cast<u8>(r.varint());
    e.duration = static_cast<i32>(r.varint());
    const bool ambient = r.u8v() != 0, particles = r.u8v() != 0, icon = r.u8v() != 0;
    while (r.u8v() != 0) r.varint(), r.varint(), r.bytes(3);  // (what is hidden under it: whoever is given it has it without)
    e.flags = static_cast<u8>((ambient ? 1 : 0) | (particles ? 2 : 0) | (icon ? 4 : 0));
    return e;
}

}  // namespace

ConsumeEffects::ConsumeEffects(proto::Reader in) {
    left_ = std::min(in.varint(), kMostConsumeEffects);
    value_ = {in.p, in.end};
}

bool ConsumeEffects::next(ConsumeEffect& out, std::vector<EffectInstance>& room) {
    out = {};
    if (!rows_.empty()) {
        const gf::Consumed& row = rows_.front();
        rows_ = rows_.subspan(1);
        out.kind = row.kind, out.amount = row.amount, out.removes = row.removes, out.sound = Sound::of(row.sound);
        out.given = instances_of(row);
        return true;
    }
    for (; left_ > 0; --left_) {
        proto::Reader in(value_);
        out.kind = in.varint();
        switch (out.kind) {
            case consume_effect::kApplyEffects:
                room.clear();
                for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                    const EffectInstance e = read_instance(in);
                    if (in.ok && instances_ > 0) --instances_, room.push_back(e);
                }
                out.given = room, out.amount = in.f32();
                break;
            case consume_effect::kRemoveEffects: {
                static_assert(proto::gen::effect::kCount <= 64);
                const Holders which(in, "minecraft:mob_effect");
                for (u32 e = 0; e < proto::gen::effect::kCount; ++e) out.removes |= u64{which.has(e)} << e;
                break;
            }
            case consume_effect::kTeleportRandomly: out.amount = in.f32(), out.trail = in.u8v() != 0; break;
            case consume_effect::kPlaySound: out.sound = read_sound(in); break;
            default: break;
        }
        value_ = {in.p, in.end};
        if (!in.ok) left_ = 1;  // (never so: what is kept has been read)
        if (out.kind == consume_effect::kTeleportRandomly && leaps_-- == 0) {
            leaps_ = 0, out = {};
            continue;
        }
        --left_;
        return in.ok;
    }
    return false;
}

namespace {

// Of a stack whose patch says something: all of it as its components stand, the patch's or the item's own.
Edible patched_edible(const ItemStack& stack) {
    Edible out;
    const Patches::Found consumable = effective(stack, component::kConsumable);
    if (consumable.state != Patches::State::kSet) return out;
    proto::Reader in(consumable.value);
    out.consumable = true;
    out.ticks = proto::java_int(static_cast<double>(in.f32() * 20.0f));
    out.drink = in.varint() == kAnimationDrink;
    out.sound = read_sound(in);
    in.u8v();  // (hasConsumeParticles: the crumbs are the clients' own)
    out.effects = ConsumeEffects(in);
    if (const Patches::Found food = effective(stack, component::kFood); food.state == Patches::State::kSet) {
        proto::Reader f(food.value);
        out.food = true;
        out.nutrition = static_cast<i32>(f.varint());
        out.saturation = f.f32();
        out.always = f.u8v() != 0;
    }
    const auto holds = [&](u32 type) { return effective(stack, type).state == Patches::State::kSet; };
    out.potion = holds(component::kPotionContents);
    out.stew = holds(component::kSuspiciousStewEffects);
    out.ominous = holds(component::kOminousBottleAmplifier);
    return out;
}

}  // namespace

Edible edible_of(const ItemStack& stack) {
    if (UNLIKELY(stack.has_patch())) return patched_edible(stack);
    Edible out;
    if (stack.empty()) return out;
    const gf::Edible& row = gf::kEdibles[gf::kEdibleOf[stack.item()]];
    if (LIKELY(row.ticks == 0)) return out;
    out.consumable = true;
    out.ticks = row.ticks;
    out.sound = Sound::of(row.sound);
    out.drink = (row.flags & gf::kDrink) != 0;
    out.food = (row.flags & gf::kFood) != 0;
    out.always = (row.flags & gf::kAlwaysEat) != 0;
    out.nutrition = row.nutrition;
    out.saturation = row.saturation;
    out.potion = (row.flags & gf::kPotion) != 0, out.stew = (row.flags & gf::kStew) != 0;
    out.ominous = (row.flags & gf::kOminous) != 0;
    out.effects = ConsumeEffects({gf::kConsumed + row.first_effect, row.effects});
    return out;
}

bool food_of(const ItemStack& stack, i32& nutrition) {
    if (stack.empty()) return false;
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found food = effective(stack, component::kFood);
        if (food.state != Patches::State::kSet) return false;
        nutrition = static_cast<i32>(proto::Reader(food.value).varint());
        return true;
    }
    const auto uneaten = std::ranges::find(gf::kUneaten, stack.item(), &gf::Uneaten::item);
    const gf::Edible& row = gf::kEdibles[gf::kEdibleOf[stack.item()]];
    if (uneaten == std::end(gf::kUneaten) && !(row.flags & gf::kFood)) return false;
    nutrition = uneaten != std::end(gf::kUneaten) ? uneaten->nutrition : row.nutrition;
    return true;
}

ItemStack remainder_of(const ItemStack& stack) {
    if (LIKELY(!stack.has_patch())) {
        const gf::Edible& row = gf::kEdibles[gf::kEdibleOf[stack.item()]];
        return row.remainder == gf::kNoItem || row.ticks == 0 ? ItemStack() : ItemStack(row.remainder, 1);
    }
    const Patches::Found left = effective(stack, component::kUseRemainder);
    if (left.state != Patches::State::kSet) return {};
    proto::Reader in(left.value);
    const u32 item = in.varint(), count = in.varint();
    return stack_of({0, item, count, {in.p, in.end}});
}

i32 use_cooldown(const ItemStack& stack) {
    if (stack.empty()) return kNoCooldown;
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kUseCooldown);
        if (f.state == Patches::State::kSet) return proto::java_int(static_cast<double>(proto::Reader(f.value).f32() * 20.0f));
        if (f.state == Patches::State::kRemoved) return kNoCooldown;
    }
    // (None of the jar's is less than a tick: gen_food's nought is none.)
    if (const gf::Edible& row = gf::kEdibles[gf::kEdibleOf[stack.item()]]; row.ticks != 0)
        return row.cooldown ? i32{row.cooldown} : kNoCooldown;
    for (u32 i = 0; i < gf::kUseCooldownCount; ++i)
        if (gf::kUseCooldowns[i].item == stack.item()) return gf::kUseCooldowns[i].ticks;
    return kNoCooldown;
}

CooldownGroup cooldown_group(const ItemStack& stack) {
    CooldownGroup g{stack.item(), {}};
    if (LIKELY(!stack.has_patch())) return g;
    const Patches::Found f = patches().find(stack.patch(), component::kUseCooldown);
    if (f.state != Patches::State::kSet) return g;
    proto::Reader in(f.value);
    in.f32();
    if (!in.u8v()) return g;
    const std::string_view name = in.str(~0u);
    // (A group that goes by an item's name is that item's.)
    if (const u32 item = world::find_item(name); item != world::kNoId) return {item, {}};
    return {0, name};
}

namespace {

constexpr u8 kShown = 2 | 4;  // "new MobEffectInstance(effect, duration, amplifier)": not ambient, visible, with its icon

// The value a stack's patch sets a component to (as item/components.cpp stored it); empty: it sets none.
std::span<const u8> set_value(const ItemStack& stack, u32 type) {
    if (!stack.has_patch()) return {};
    const Patches::Found f = patches().find(stack.patch(), type);
    return f.state == Patches::State::kSet ? f.value : std::span<const u8>{};
}

}  // namespace

bool patch_sets(const ItemStack& stack, u32 type) { return !set_value(stack, type).empty(); }

void potion_effects(const ItemStack& stack, std::vector<EffectInstance>& out) {
    const std::span<const u8> value = set_value(stack, component::kPotionContents);
    if (value.empty()) return;
    // PotionContents.STREAM_CODEC as it is kept: the potion, a colour, the custom effects (each a
    // MobEffectInstance with nothing under it), a name.
    proto::Reader r(value.data(), value.size());
    if (r.u8v()) {
        const u32 potion = r.varint();
        if (potion < proto::gen::effect::kPotionCount) {
            const proto::gen::effect::Potion& p = proto::gen::effect::kPotions[potion];
            for (u32 i = 0; i < p.count; ++i) out.push_back(proto::gen::effect::kPotionEffects[p.first + i]);
        }
    }
    if (r.u8v()) r.be32();
    for (u32 n = std::min(r.varint(), kMostGiven); n > 0 && r.ok; --n) {
        const EffectInstance e = read_instance(r);
        if (r.ok) out.push_back(e);
    }
}

ItemStack with_effect_added(const ItemStack& stack, const EffectInstance& effect) {
    // PotionContents.STREAM_CODEC as a stack keeps it: an optional potion, an optional colour, the custom effects (each
    // a MobEffectInstance's id and details, nothing under it), an optional name. EMPTY is none of the four.
    static constexpr u8 kEmpty[] = {0, 0, 0, 0};
    const Patches::Found f = effective(stack, component::kPotionContents);
    const std::span<const u8> was = f.state == Patches::State::kSet && !f.value.empty() ? f.value : std::span<const u8>(kEmpty);
    proto::Reader r(was);
    if (r.u8v()) r.varint();
    if (r.u8v()) r.be32();
    const u8* const head = r.p;
    const u32 n = r.varint();
    const u8* const listed = r.p;
    for (u32 i = 0; i < n && r.ok; ++i) {
        r.varint(), r.varint(), r.varint(), r.u8v(), r.u8v(), r.u8v();
        if (r.u8v()) return stack;  // (one with what lay under it: not what a stack keeps)
    }
    if (!r.ok) return stack;
    const u8* const tail = r.p;
    std::vector<u8> v(was.data(), head);
    u8 n_bytes[16];  // (put_varint stores eight bytes, whatever the number's length)
    v.insert(v.end(), n_bytes, proto::put_varint(n_bytes, n + 1));
    v.insert(v.end(), listed, tail);
    for (const u32 x : {u32{effect.effect}, u32{effect.amplifier}, static_cast<u32>(effect.duration)})
        v.insert(v.end(), n_bytes, proto::put_varint(n_bytes, x));
    v.push_back(effect.flags & 1 ? 1 : 0), v.push_back(effect.flags & 2 ? 1 : 0), v.push_back(effect.flags & 4 ? 1 : 0);
    v.push_back(0);  // (nothing under it)
    v.insert(v.end(), tail, was.data() + was.size());
    PatchBuilder patch(stack.patch());
    patch.set(component::kPotionContents, v);
    PatchId id = 0;
    if (patch.build(id) != Verdict::kOk) return stack;
    return ItemStack(stack.item(), stack.count(), sanitized(stack.item(), id));
}

namespace {

constexpr i32 kBasePotionColour = -13083194;  // PotionContents.BASE_POTION_COLOR

constexpr u32 potion_named(std::string_view name) {
    for (u32 i = 0; i < proto::gen::static_registry::kPotionCount; ++i)
        if (proto::gen::static_registry::kPotionNames[i] == name) return i;
    return ~0u;
}
constexpr u32 kWater = potion_named("minecraft:water");  // Potions.WATER
static_assert(kWater != ~0u);

// PotionContents.getColor, and whether the contents are EMPTY.
i32 contents_color(const ItemStack& stack, bool& empty) {
    empty = true;
    const Patches::Found f = effective(stack, component::kPotionContents);
    if (f.state != Patches::State::kSet || f.value.empty()) return kBasePotionColour;
    proto::Reader r(f.value.data(), f.value.size());
    i64 red = 0, green = 0, blue = 0, weight = 0;
    const auto mix = [&](u32 effect, u32 amplifier, bool visible) {
        if (!visible || effect >= proto::gen::effect::kCount) return;
        const u32 colour = proto::gen::effect::kInfo[effect].colour;
        const i64 strength = static_cast<i64>(amplifier) + 1;
        red += strength * ((colour >> 16) & 255), green += strength * ((colour >> 8) & 255), blue += strength * (colour & 255);
        weight += strength;
    };
    const bool has_potion = r.u8v() != 0;
    if (has_potion) {
        const u32 potion = r.varint();
        if (potion < proto::gen::effect::kPotionCount) {
            const proto::gen::effect::Potion& p = proto::gen::effect::kPotions[potion];
            for (u32 i = 0; i < p.count; ++i) {
                const EffectInstance& e = proto::gen::effect::kPotionEffects[p.first + i];
                mix(e.effect, e.amplifier, (e.flags & 2) != 0);
            }
        }
    }
    const bool has_colour = r.u8v() != 0;
    const i32 colour = has_colour ? static_cast<i32>(r.be32()) : 0;
    const u32 custom = r.varint();
    for (u32 n = std::min(custom, kMostGiven); n > 0 && r.ok; --n) {
        const u32 effect = r.varint(), amplifier = r.varint();
        r.varint();  // (its duration)
        r.u8v();     // (ambient)
        const bool visible = r.u8v() != 0;
        r.u8v(), r.u8v();  // (its icon; what lay under it: not kept)
        mix(effect, amplifier, visible);
    }
    const bool named = custom <= kMostGiven && r.u8v() != 0;
    if (!r.ok) return kBasePotionColour;
    empty = !has_potion && !has_colour && custom == 0 && !named;  // PotionContents.EMPTY
    if (has_colour) return colour;
    if (weight == 0) return kBasePotionColour;
    // "ARGB.color(red / totalWeight, green / totalWeight, blue / totalWeight)": opaque
    return static_cast<i32>(0xFF000000u | static_cast<u32>(red / weight) << 16 | static_cast<u32>(green / weight) << 8 |
                            static_cast<u32>(blue / weight));
}

}  // namespace

i32 potion_color(const ItemStack& stack) {
    bool empty;
    const i32 colour = contents_color(stack, empty);
    return empty ? -1 : colour;
}

bool PotionFacts::is_water() const { return plain && potion == kWater; }

PotionFacts potion_facts(const ItemStack& stack) {
    PotionFacts out;
    out.colour = contents_color(stack, out.empty);
    if (out.empty) return out;
    const Patches::Found f = effective(stack, component::kPotionContents);
    proto::Reader r(f.value.data(), f.value.size());
    u32 custom = 0;
    if (r.u8v() != 0) {
        const u32 potion = r.varint();
        if (potion < proto::gen::effect::kPotionCount) out.some = true, out.potion = potion;
    }
    if (r.u8v() != 0) r.be32();
    custom = r.varint();
    if (!r.ok) return {};
    out.has_effects = custom != 0;
    if (out.some) {
        const proto::gen::effect::Potion& p = proto::gen::effect::kPotions[out.potion];
        out.has_effects |= p.count != 0;
        for (u32 i = 0; i < p.count; ++i)
            out.instant |= proto::gen::effect::kInfo[proto::gen::effect::kPotionEffects[p.first + i].effect].instantaneous;
        out.plain = custom == 0;
        if (out.plain) out.tags = p.tags;
    }
    return out;
}

ItemStack potion_stack(u32 item, u32 potion) {
    u8 value[16];  // (put_varint stores eight bytes, whatever the number's length)
    u8* p = value;
    *p++ = 1;
    p = proto::put_varint(p, potion);
    *p++ = 0, *p++ = 0, *p++ = 0;
    PatchBuilder patch;
    patch.set(component::kPotionContents, {value, static_cast<usize>(p - value)});
    PatchId id = 0;
    if (patch.build(id) != Verdict::kOk) return ItemStack(item, 1);
    return ItemStack(item, 1, sanitized(item, id));
}

ItemStack water_bottle() { return potion_stack(proto::gen::item::kPotion, kWater); }

float potion_duration_scale(const ItemStack& stack) {
    // (The stack's own, or its item's: an arrow with a potion gives an eighth of the time, by its item.)
    const Patches::Found f = effective(stack, component::kPotionDurationScale);
    const std::span<const u8> value = f.state == Patches::State::kSet ? f.value : std::span<const u8>{};
    if (value.size() != 4) return 1.0f;
    proto::Reader r(value.data(), value.size());
    return r.f32();
}

void stew_effects(const ItemStack& stack, std::vector<EffectInstance>& out) {
    const std::span<const u8> value = set_value(stack, component::kSuspiciousStewEffects);
    if (value.empty()) return;
    proto::Reader r(value.data(), value.size());
    for (u32 n = std::min(r.varint(), kMostGiven); n > 0 && r.ok; --n) {
        EffectInstance e{};
        e.effect = static_cast<u8>(r.varint());
        e.duration = static_cast<i32>(r.varint());
        e.flags = kShown;
        if (r.ok) out.push_back(e);
    }
}

ItemStack suspicious_stew(std::span<const u8> value) {
    PatchBuilder patch;
    patch.set(component::kSuspiciousStewEffects, value);
    PatchId id = 0;
    if (patch.build(id) != Verdict::kOk) return ItemStack(proto::gen::item::kSuspiciousStew, 1);
    return ItemStack(proto::gen::item::kSuspiciousStew, 1, sanitized(proto::gen::item::kSuspiciousStew, id));
}

u32 ominous_amplifier(const ItemStack& stack) {
    const std::span<const u8> value = set_value(stack, component::kOminousBottleAmplifier);
    if (value.empty()) return 0;
    proto::Reader r(value.data(), value.size());
    return r.varint();
}

bool death_protection(const ItemStack& stack, ConsumeEffects& effects) {
    if (stack.empty()) return false;
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kDeathProtection);
        if (f.state == Patches::State::kRemoved) return false;
        if (f.state == Patches::State::kSet) {
            effects = ConsumeEffects(proto::Reader(f.value));
            return true;
        }
    }
    for (const gf::DeathProtection& d : gf::kDeathProtection) {
        if (d.item != stack.item()) continue;
        effects = ConsumeEffects({gf::kConsumed + d.first, d.count});
        return true;
    }
    return false;
}

bool teleports_onto(u32 block) {
    DCHECK(block < gf::kBlockWords * 64);
    return (gf::kTeleportsOnto[block >> 6] >> (block & 63)) & 1;
}

bool is_candle(u32 item) {
    for (const u16 candle : gf::kCandles)
        if (candle == item) return true;
    return false;
}

bool is_shulker_box(u32 item) {
    const u32 block = world::item_info(item).block;
    return block != proto::gen::kNoBlock && world::block_info(block).kind == proto::gen::block_kind::kShulkerBox;
}

bool is_axe(u32 item) {
    for (const u16 axe : gf::kAxes)
        if (axe == item) return true;
    return false;
}

bool is_washed_of_dye(u32 item) {
    for (const u16 washed : gf::kWashed)
        if (washed == item) return true;
    return false;
}

bool is_beacon_payment(u32 item) {
    for (const u16 paid : gf::kBeaconPayments)
        if (paid == item) return true;
    return false;
}

bool is_bookshelf_book(u32 item) {
    for (const u16 book : gf::kBookshelfBooks)
        if (book == item) return true;
    return false;
}

bool is_cart_fuel(u32 item) {
    for (const u16 fuel : gf::kFurnaceMinecartFuel)
        if (fuel == item) return true;
    return false;
}

bool is_lectern_book(u32 item) {
    for (const u16 book : gf::kLecternBooks)
        if (book == item) return true;
    return false;
}

u32 brewing_fuel(const ItemStack& stack) {
    if (stack.empty()) return 0;
    if (UNLIKELY(stack.has_patch()) && patches().find(stack.patch(), component::kBrewingFuel).state != Patches::State::kInherit)
        return 0;
    for (const gf::BrewingFuel& fuel : gf::kBrewingFuels)
        if (fuel.item == stack.item()) return fuel.uses;
    return 0;
}

bool said_brewing_fuel(const ItemStack& stack, Resolvable& uses, Resolvable& speed) {
    if (LIKELY(!stack.has_patch())) return false;
    const Patches::Found f = patches().find(stack.patch(), component::kBrewingFuel);
    if (f.state != Patches::State::kSet) return false;
    proto::Reader in(f.value);
    uses = read_resolvable(in);
    speed = read_resolvable(in);
    return true;
}

bool is_brewing_fuel(const ItemStack& stack) {
    Resolvable uses, speed;
    return brewing_fuel(stack) != 0 || said_brewing_fuel(stack, uses, speed);
}

bool said_compostable(const ItemStack& stack, Resolvable& layers) {
    if (LIKELY(!stack.has_patch())) return false;
    const Patches::Found f = patches().find(stack.patch(), component::kCompostable);
    if (f.state != Patches::State::kSet) return false;
    proto::Reader in(f.value);
    layers = read_resolvable(in);
    return true;
}

bool compostable(const ItemStack& stack) {
    if (stack.empty()) return false;
    if (UNLIKELY(stack.has_patch()))
        if (const auto state = patches().find(stack.patch(), component::kCompostable).state; state != Patches::State::kInherit)
            return state == Patches::State::kSet;
    return gf::kCompostChance[stack.item()] != 0;
}

bool douses_campfires(u32 item) {
    for (const u16 douser : gf::kDousers)
        if (douser == item) return true;
    return false;
}

Song song_by_id(u32 id) { return {id, gf::kJukeboxSongs[id].ticks, gf::kJukeboxSongs[id].comparator}; }

bool song_of(const ItemStack& stack, Song& out) {
    if (stack.empty()) return false;
    const Patches::Found playable = effective(stack, component::kJukeboxPlayable);
    if (playable.state != Patches::State::kSet) return false;
    proto::Reader r(playable.value);
    const u32 holder = r.varint();  // (a Holder: the song's id + 1 - one that is written out is not read)
    if (!r.ok || holder == 0 || holder > std::size(gf::kJukeboxSongs)) return false;
    out = song_by_id(holder - 1);
    return true;
}

const Instrument* instrument_of(const ItemStack& stack) {
    if (stack.empty()) return nullptr;
    const Patches::Found played = effective(stack, component::kInstrument);
    if (played.state != Patches::State::kSet) return nullptr;
    const u32 holder = proto::Reader(played.value).varint();  // (a Holder: its id + 1 - one that is written out is not read)
    static constexpr auto kAll = [] {
        std::array<Instrument, std::size(gf::kInstruments)> all{};
        for (usize i = 0; i < all.size(); ++i)
            all[i] = {gf::kInstruments[i].sound, gf::kInstruments[i].ticks, gf::kInstruments[i].range};
        return all;
    }();
    return holder == 0 || holder > kAll.size() ? nullptr : &kAll[holder - 1];
}

bool is_note_block_top(u32 item) {
    for (const u16 head : gf::kNoteTops)
        if (head == item) return true;
    return false;
}

}  // namespace item
