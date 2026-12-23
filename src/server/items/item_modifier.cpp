// SPDX-License-Identifier: GPL-3.0-or-later
// A loot modifier that somebody wrote out, read and carried out (server/items/item_modifier.hpp says what is read). From the
// 26.3 jar, each case by its class:
//   LootItemFunctions (DIRECT_CODEC: `type`, or a list - SequenceFunction.INLINE_CODEC), LootItemConditionalFunction (one
//   `condition`), LootItemCondition, ContextIntProviders, ContextFloatProviders, ItemPredicate, MinMaxBounds, ListOperation,
//   HolderSetCodec (a name, "#" and a tag's, or a list of names), RegistryFileCodec (an entry's name, or it written out).
//
// A stack is worked on as one of it and a count beside it: a function may count to where no stack goes, or to less than nought,
// and the next one goes on from there - it is ItemCommands that cuts what is left at the end. What has no count is none to any
// function but those that count (ItemStack.isEmpty): vanilla's setters write what they set into it all the same, which shows if
// a later function counts it back. Here it does not.
#include "server/items/item_modifier.hpp"

#include <algorithm>
#include <cmath>

#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "server/commands/command.hpp"
#include "text/component.hpp"
#include "world/block.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using item::ItemStack;
namespace component = item::component;
namespace gen = proto::gen;
namespace sreg = proto::gen::static_registry;
namespace reg = proto::reg;
using State = item::Patches::State;

namespace {

constexpr i32 kMostRounds = 65536;  // BinomialDistributionGenerator draws once for each of `n`, which may be any int
constexpr i32 kMostLines = 256;     // ItemLore.MAX_LINES

// ---------------------------------------------------------------------------- names

// Identifier.parse, as a registry's codec has a name: "set_count" is "minecraft:set_count".
std::string full_name(nbt::Tag tag) {
    std::string name = tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : std::string();
    if (!name.empty() && name.find(':') == std::string::npos) name.insert(0, "minecraft:");
    return name;
}
// ...without the namespace that all of these have; "" for another's.
std::string_view plain_name(std::string_view full) {
    constexpr std::string_view kSpace = "minecraft:";
    return full.starts_with(kSpace) ? full.substr(kSpace.size()) : std::string_view();
}

bool no(std::string& why, std::string text) {
    why = std::move(text);
    return false;
}
bool missing(std::string& why, std::string_view key) { return no(why, "No key " + std::string(key)); }
bool not_read(std::string& why, std::string what) { return no(why, what + " is not read by this server yet"); }

template <class Names>
i32 index_of(const Names& names, std::string_view name) {
    i32 i = 0;
    for (const auto& n : names) {
        if (n == name) return i;
        ++i;
    }
    return -1;
}
i32 find_item(std::string_view name) {
    const u32 id = world::find_item(name);
    return id == world::kNoId ? -1 : static_cast<i32>(id);
}
i32 find_enchantment(std::string_view name) { return index_of(reg::enchantment::kNames, name); }
i32 find_potion(std::string_view name) { return index_of(sreg::kPotionNames, name); }
i32 find_instrument(std::string_view name) { return index_of(reg::instrument::kNames, name); }
i32 find_effect(std::string_view name) {
    i32 i = 0;
    for (const gen::effect::Info& info : gen::effect::kInfo) {
        if (info.name == name) return i;
        ++i;
    }
    return -1;
}

using Find = i32 (*)(std::string_view name);

// An entry of a registry by its name (Registry.holderByNameCodec).
bool entry(nbt::Tag in, std::string_view key, Find find, u32& out, std::string& why) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return missing(why, key);
    const std::string name = full_name(tag);
    const i32 id = find(name);
    if (id < 0) return no(why, "Unknown " + std::string(key) + " '" + name + "'");
    out = static_cast<u32>(id);
    return true;
}

// RegistryCodecs.holderSet: "#" and a tag's name, an entry's name, or a list of them - in its order, each as often as it is
// there.
bool entries(nbt::Tag tag, std::string_view registry, Find find, std::vector<u16>& out, std::string& why) {
    const auto one = [&](nbt::Tag t) {
        const std::string name = full_name(t);
        const i32 id = find(name);
        if (id < 0) return no(why, "Unknown entry '" + name + "' of " + std::string(registry));
        out.push_back(static_cast<u16>(id));
        return true;
    };
    if (tag.type == nbt::kString && tag.str().starts_with('#')) {
        std::string name = nbt::to_utf8(tag.str()).substr(1);
        if (name.find(':') == std::string::npos) name.insert(0, "minecraft:");
        return cmd::tag_members(registry, name, out) || no(why, "Unknown tag '#" + name + "' of " + std::string(registry));
    }
    if (tag.type == nbt::kString) return one(tag);
    if (tag.type != nbt::kList) return no(why, "Not a list of names of " + std::string(registry));
    for (const nbt::Tag t : tag.elements())
        if (!one(t)) return false;
    return true;
}

// Codec.BOOL.optionalFieldOf(key, or_else)
bool boolean(nbt::Tag in, std::string_view key, bool or_else, bool& out, std::string& why) {
    const nbt::Tag tag = in.get(key);
    out = or_else;
    if (!tag) return true;
    if (!tag.numeric()) return no(why, "Not a boolean: " + std::string(key));
    out = tag.as_bool();
    return true;
}
// ExtraCodecs.NON_NEGATIVE_INT.optionalFieldOf(key)
bool at_least_nought(nbt::Tag in, std::string_view key, i32& out, std::string& why) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return true;
    if (!tag.numeric() || tag.as_int() < 0) return no(why, "Value must be non-negative: " + std::string(key));
    out = tag.as_int();
    return true;
}

// ---------------------------------------------------------------------------- numbers

// ContextIntProviders.CODEC / ContextFloatProviders.CODEC: a bare number, or one that says its type. (The name of one a data pack
// has is not read.) What it may come to is put together from its terms' as they are read: a term is looked at once, however
// deep it lies - who types a line sends it for every letter of it (command_suggestion).
bool number_of(nbt::Tag tag, bool whole, LootNumber& out, std::string& why) {
    const auto constant = [&](nbt::Tag v) {
        out.kind = LootNumber::kConstant;
        out.whole = whole ? v.as_int() : 0;
        out.part = whole ? 0.0f : v.as_float();
        out.least = out.most = out.whole;
        return true;
    };
    const auto terms = [&](std::string_view a, bool a_whole, std::string_view b, bool b_whole) {
        const nbt::Tag first = tag.get(a), second = tag.get(b);
        if (!first || !second) return missing(why, first ? b : a);
        out.terms.resize(2);
        if (!number_of(first, a_whole, out.terms[0], why) || !number_of(second, b_whole, out.terms[1], why)) return false;
        out.rounds = out.terms[0].rounds + out.terms[1].rounds;
        return true;
    };
    if (tag.numeric()) return constant(tag);
    if (tag.type == nbt::kString) return not_read(why, "A number by its name (" + full_name(tag) + ")");
    if (tag.type != nbt::kCompound) return no(why, "Not a number");
    const std::string name = full_name(tag.get("type"));
    const std::string_view type = plain_name(name);
    if (type == "constant") {
        const nbt::Tag value = tag.get("value");
        return value.numeric() ? constant(value) : missing(why, "value");
    }
    if (type == "uniform") {
        out.kind = LootNumber::kUniform;
        if (!terms("min", whole, "max", whole)) return false;
        out.least = out.terms[0].least, out.most = std::max(out.terms[0].most, out.terms[1].most);
        // ("nextInt(max - min + 1)" throws where that is no positive int, and the command ends in an unexpected error.)
        if (out.most - out.least >= INT32_MAX) return no(why, "Too wide a range for a number");
        return true;
    }
    if (type == "binomial" && whole) {
        out.kind = LootNumber::kBinomial;
        if (!terms("n", true, "p", false)) return false;
        out.most = std::max<i64>(out.terms[0].most, 0);
        out.rounds += out.most;
        return out.most <= kMostRounds || not_read(why, "A binomial number of more than 65536 rounds");
    }
    return not_read(why, "The number '" + name + "'");
}
bool number_field(nbt::Tag in, std::string_view key, bool whole, LootNumber& out, std::string& why) {
    const nbt::Tag tag = in.get(key);
    return tag ? number_of(tag, whole, out, why) : missing(why, key);
}

// ContextFloatProvider.getFloatUnsafe, and getFloat: what is no finite number is nought - asked of the whole, not of its terms.
float raw_float(const LootNumber& n, const loot::Draws& r) {
    if (n.kind != LootNumber::kUniform) return n.part;
    const float lo = raw_float(n.terms[0], r), hi = raw_float(n.terms[1], r);
    return lo >= hi ? lo : r.next_float(r.user) * (hi - lo) + lo;  // Mth.nextFloat
}
float float_of(const LootNumber& n, const loot::Draws& r) {
    const float v = raw_float(n, r);
    return std::isfinite(v) ? v : 0.0f;
}
// ContextIntProvider.getIntUnsafe - false: it threw (getFloatOrThrow of a `p` that is not finite) -, and getInt: nought, then.
bool raw_int(const LootNumber& n, const loot::Draws& r, i32& out) {
    switch (n.kind) {
        case LootNumber::kUniform: {  // Mth.nextInt
            i32 lo, hi;
            if (!raw_int(n.terms[0], r, lo) || !raw_int(n.terms[1], r, hi)) return false;
            out = lo >= hi ? lo : r.next_int(r.user, hi - lo + 1) + lo;
            return true;
        }
        case LootNumber::kBinomial: {
            i32 rounds;
            if (!raw_int(n.terms[0], r, rounds)) return false;
            const float p = raw_float(n.terms[1], r);
            if (!std::isfinite(p)) return false;
            out = 0;
            for (i32 i = 0; i < rounds; ++i) out += r.next_float(r.user) < p;
            return true;
        }
        default: out = n.whole; return true;
    }
}
i32 int_of(const LootNumber& n, const loot::Draws& r) {
    i32 v;
    return raw_int(n, r, v) ? v : 0;
}

// ---------------------------------------------------------------------------- conditions

bool condition_of(nbt::Tag tag, LootCondition& out, std::string& why) {
    // The three predicates of the jar's own pack ask for a tool or a block (tool/can_shear, tool/can_silk_touch,
    // block/fast_cooking), of which there is none.
    if (tag.type == nbt::kString) {
        const std::string name = full_name(tag);
        const std::string_view plain = plain_name(name);
        if (plain != "tool/can_shear" && plain != "tool/can_silk_touch" && plain != "block/fast_cooking")
            return no(why, "Unknown predicate '" + name + "'");
        out.kind = LootCondition::kNever;
        return true;
    }
    if (tag.type != nbt::kCompound) return no(why, "Not a condition");
    const std::string name = full_name(tag.get("type"));
    const std::string_view type = plain_name(name);
    if (type == "survives_explosion") return true;  // (there is no EXPLOSION_RADIUS)
    // What asks for a parameter a command's context does not have: LAST_DAMAGE_PLAYER, TOOL, BLOCK_STATE, DAMAGE_SOURCE. (What
    // else such a one says is not looked at.)
    if (type == "killed_by_player" || type == "match_tool" || type == "match_block" || type == "damage_source_properties") {
        out.kind = LootCondition::kNever;
        return true;
    }
    if (type == "random_chance") {
        out.kind = LootCondition::kChance;
        return number_field(tag, "chance", false, out.chance, why);
    }
    if (type == "table_bonus") {  // BonusLevelTableCondition, of the level that no tool has
        u32 enchantment;
        if (!entry(tag, "enchantment", &find_enchantment, enchantment, why)) return false;
        const nbt::Tag chances = tag.get("chances");
        if (!chances.collection() || chances.size() == 0) return missing(why, "chances");
        const nbt::Tag first = *chances.elements().begin();
        if (!first.numeric()) return no(why, "Not a number");
        // (A bare float, which is not asked whether it is finite: what is more than any draw is always, and no number is never.)
        out.kind = LootCondition::kChance;
        out.chance.part = first.as_float() > 0.0f ? std::min(first.as_float(), 1.0f) : 0.0f;
        return true;
    }
    if (type == "weather_check") {
        out.kind = LootCondition::kWeather;
        for (const auto& [key, to] : {std::pair{"raining", &out.raining}, std::pair{"thundering", &out.thundering}}) {
            const nbt::Tag asked = tag.get(key);
            if (!asked) continue;
            if (!asked.numeric()) return no(why, "Not a boolean: " + std::string(key));
            *to = asked.as_bool() ? 1 : 0;
        }
        return true;
    }
    if (type == "inverted") {
        out.kind = LootCondition::kInverted;
        const nbt::Tag term = tag.get("term");
        out.terms.resize(1);
        return term ? condition_of(term, out.terms[0], why) : missing(why, "term");
    }
    if (type == "all_of" || type == "any_of") {
        out.kind = type == "all_of" ? LootCondition::kAllOf : LootCondition::kAnyOf;
        const nbt::Tag terms = tag.get("terms");
        if (!terms) return missing(why, "terms");
        if (terms.type != nbt::kList) return condition_of(terms, out.terms.emplace_back(), why);
        for (const nbt::Tag t : terms.elements())
            if (!condition_of(t, out.terms.emplace_back(), why)) return false;
        return true;
    }
    return not_read(why, "The condition '" + name + "'");
}

bool holds(const LootCondition& c, const ModifierContext& ctx) {
    switch (c.kind) {
        case LootCondition::kNever: return false;
        case LootCondition::kChance: {
            const float chance = float_of(c.chance, ctx.draws);
            return ctx.draws.next_float(ctx.draws.user) < chance;
        }
        case LootCondition::kAllOf:
            return std::all_of(c.terms.begin(), c.terms.end(), [&](const LootCondition& t) { return holds(t, ctx); });
        case LootCondition::kAnyOf:
            return std::any_of(c.terms.begin(), c.terms.end(), [&](const LootCondition& t) { return holds(t, ctx); });
        case LootCondition::kInverted: return !holds(c.terms[0], ctx);
        case LootCondition::kWeather:
            return (c.raining < 0 || (c.raining != 0) == ctx.raining) &&
                   (c.thundering < 0 || (c.thundering != 0) == ctx.thundering);
        default: return true;
    }
}

// ---------------------------------------------------------------------------- what is set on a stack

// ItemStack.set: what no patch holds - or its value is one that is not read - is not set.
void set_value(ItemStack& s, u32 type, std::span<const u8> value) {
    base::ByteBuf read;
    if (s.empty() || item::check_value(type, value, read, item::Known::kTexts) != item::Verdict::kOk) return;
    item::PatchBuilder patch(s.patch());
    patch.set(type, {read.data, read.len});
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), item::sanitized(s.item(), id));
}
void put_number(base::ByteBuf& out, u32 v) { out.commit(proto::put_varint(out.reserve(proto::kVarIntMaxBytes), v)); }
void set_number(ItemStack& s, u32 type, u32 v) {
    base::ByteBuf value;
    put_number(value, v);
    set_value(s, type, {value.data, value.len});
}
// The component as the stack has it, empty where it has none.
std::span<const u8> value_of(const ItemStack& s, u32 type) {
    const item::Patches::Found found = item::effective(s, type);
    return found.state == State::kSet ? found.value : std::span<const u8>{};
}

// ItemStack.transmuteCopy: the same stack of another item.
ItemStack transmuted(const ItemStack& s, u32 item) {
    item::PatchId patch = s.patch();
    if (patch) item::patches().retain(patch);
    return ItemStack(item, s.count(), item::sanitized(item, patch));
}

// PotionContents.withPotion: the potion, and all else that was in it.
void set_potion(ItemStack& s, u32 potion) {
    const std::span<const u8> had = value_of(s, component::kPotionContents);
    base::ByteBuf value;
    *value.reserve(1) = 1;
    value.commit(value.data + value.len + 1);
    put_number(value, potion);
    if (had.empty()) {
        constexpr u8 kNothingElse[] = {0, 0, 0};  // no colour, no effects, no name
        value.append(kNothingElse, sizeof kNothingElse);
    } else {
        proto::Reader in(had);
        if (in.u8v()) in.varint();
        const std::span<const u8> rest = in.bytes(in.remaining());
        value.append(rest.data(), rest.size());
    }
    set_value(s, component::kPotionContents, {value.data, value.len});
}

// ItemLore's lines, each as the text it is.
std::vector<std::vector<u8>> lines_of(const ItemStack& s) {
    std::vector<std::vector<u8>> lines;
    proto::Reader in(value_of(s, component::kLore));
    if (in.remaining() == 0) return lines;
    const u32 n = in.varint();
    std::span<const u8> rest = in.bytes(in.remaining());
    for (u32 i = 0; i < n; ++i) {
        nbt::Doc doc;
        if (doc.parse(rest, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) break;
        lines.emplace_back(rest.begin(), rest.begin() + doc.size());
        rest = rest.subspan(doc.size());
    }
    return lines;
}

// ListOperation.apply, for no more than 256: what goes wrong leaves the lines that were there.
std::vector<std::vector<u8>> changed_lines(const ItemModifier& how, std::vector<std::vector<u8>> was) {
    const std::vector<std::vector<u8>>& now = how.lines;
    if (how.mode == ItemModifier::kReplaceAll) return now;
    const usize had = was.size();
    const usize at = how.mode == ItemModifier::kAppend ? had : static_cast<usize>(how.offset);
    if (at > had) return was;
    usize resume = at;
    if (how.mode == ItemModifier::kReplaceSection)
        resume = std::min(had, at + (how.size >= 0 ? static_cast<usize>(how.size) : now.size()));
    if (at + now.size() + (had - resume) > static_cast<usize>(kMostLines)) return was;
    was.erase(was.begin() + static_cast<std::ptrdiff_t>(at), was.begin() + static_cast<std::ptrdiff_t>(resume));
    was.insert(was.begin() + static_cast<std::ptrdiff_t>(at), now.begin(), now.end());
    return was;
}

// ---------------------------------------------------------------------------- the functions

// One of the stack, and how many there are: see the top.
struct Work {
    ItemStack one;
    i32 count = 0;

    explicit Work(const ItemStack& s) : one(s.with_count(1)), count(static_cast<i32>(s.count())) {}
    bool empty() const { return one.empty() || count <= 0; }  // ItemStack.isEmpty
    i32 shown() const { return empty() ? 0 : count; }         // getCount
    void become(ItemStack s) {                                // another stack, of so many
        count = static_cast<i32>(s.count());
        one = s.with_count(1);
    }
};

void run(const ItemModifier& f, Work& w, const ModifierContext& ctx);

void apply(const ItemModifier& f, Work& w, const ModifierContext& ctx) {
    if (f.condition.empty() || holds(f.condition[0], ctx)) run(f, w, ctx);
}

ItemStack cut(const Work& w) {
    if (w.empty()) return {};
    return w.one.with_count(static_cast<u32>(std::min(w.count, static_cast<i32>(w.one.max_stack()))));
}

void set_components(const ItemModifier& f, Work& w) {  // ItemStack.applyComponentsAndValidate
    nbt::Doc doc;
    item::PatchId given = 0;
    if (doc.parse(f.bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        item::patch_from_nbt(doc.root(), given) != item::Verdict::kOk || given == 0)
        return;
    item::PatchBuilder patch(w.one.patch());
    const std::span<const u8> wire = item::patches().wire(given);
    for (const item::Patches::Entry& e : item::patches().entries(given)) {
        if (e.removed)
            patch.remove(e.type);
        else
            patch.set(e.type, wire.subspan(e.off, e.len));
    }
    item::PatchId made = 0;
    const bool built = patch.build(made) == item::Verdict::kOk;
    item::patches().release(given);
    if (!built) return;
    ItemStack now(w.one.item(), 1, item::sanitized(w.one.item(), made));
    // validateStrict: what is not right is as it was ("restorePatch").
    u32 held, most;
    if (now.damageable_and_stackable() || !item::contained_sizes_fit(now, held, most) ||
        w.count > static_cast<i32>(now.max_stack()))
        return;
    w.one = std::move(now);
}

void run(const ItemModifier& f, Work& w, const ModifierContext& ctx) {
    const loot::Draws& r = ctx.draws;
    const auto next_int = [&](i32 bound) { return r.next_int(r.user, bound); };
    switch (f.kind) {
        case ItemModifier::kSequence:
            for (const ItemModifier& each : f.terms) apply(each, w, ctx);
            return;
        case ItemModifier::kSetCount: {  // (Java's int: it wraps)
            const u32 base = f.flag ? static_cast<u32>(w.shown()) : 0u;
            w.count = static_cast<i32>(base + static_cast<u32>(int_of(f.number, r)));
            return;
        }
        case ItemModifier::kLimitCount: {  // IntLimit.clamp
            const i32 n = w.shown();
            usize at = 0;
            const i32 least = f.has_least ? int_of(f.bounds[at++], r) : INT32_MIN;
            const i32 most = f.has_most ? int_of(f.bounds[at], r) : INT32_MAX;
            w.count = std::min(std::max(n, least), most);  // Mth.clamp: of ends that cross, the upper one
            return;
        }
        case ItemModifier::kFiltered: {
            const bool passes = f.filter.test(w.empty() ? ItemStack() : w.one, w.shown());
            const usize fail = f.has_pass ? 1 : 0;
            if (passes ? f.has_pass : f.terms.size() > fail) apply(f.terms[passes ? 0 : fail], w, ctx);
            return;
        }
        case ItemModifier::kDiscard: w.one = {}, w.count = 0; return;
        case ItemModifier::kNothing: return;
        default: break;
    }
    if (w.empty()) {
        // "transmuteCopy", "copyWithCount" of what is empty: ItemStack.EMPTY.
        if (f.kind == ItemModifier::kSetItem || f.kind == ItemModifier::kSetRandomDyes) w.one = {}, w.count = 0;
        return;
    }
    switch (f.kind) {
        case ItemModifier::kSetItem: w.one = transmuted(w.one, f.id); break;
        case ItemModifier::kEnchantWithLevels: {  // EnchantmentHelper.enchantItem
            const i32 cost = int_of(f.number, r);
            std::vector<u16> all;
            if (f.any)
                for (u32 e = 0; e < reg::enchantment::kCount; ++e) all.push_back(static_cast<u16>(e));
            proto::Reader enchantable(value_of(w.one, component::kEnchantable));
            const u32 value = enchantable.remaining() ? enchantable.varint() : 0;
            loot::Chosen chosen[loot::kMostChosen];
            const u32 n = loot::select_enchantments(r, w.one.item(), value, cost, f.any ? all : f.ids, chosen);
            if (w.one.item() == gen::item::kBook) w.become(ItemStack(gen::item::kEnchantedBook, 1));
            for (u32 i = 0; i < n; ++i) loot::enchant_stack(w.one, chosen[i].enchantment, chosen[i].level);
            break;
        }
        case ItemModifier::kEnchantRandomly: {
            const bool book = w.one.item() == gen::item::kBook, check = !book && f.flag;
            std::vector<u16> fit;
            const auto consider = [&](u16 e) {
                if (!check || loot::enchantment_supports(e, w.one.item())) fit.push_back(e);
            };
            if (f.any)
                for (u32 e = 0; e < reg::enchantment::kCount; ++e) consider(static_cast<u16>(e));
            else
                for (const u16 e : f.ids) consider(e);
            if (fit.empty()) break;  // Util.getRandomSafe: no draw
            const u32 e = fit[static_cast<usize>(next_int(static_cast<i32>(fit.size())))];
            const i32 most = static_cast<i32>(loot::enchantment_max_level(e));
            const i32 level = most <= 1 ? 1 : next_int(most) + 1;  // Mth.nextInt(random, 1, most)
            if (book) w.become(ItemStack(gen::item::kEnchantedBook, 1));
            loot::enchant_stack(w.one, e, level);
            break;
        }
        case ItemModifier::kSetEnchantments:
            if (w.one.item() == gen::item::kBook) w.one = transmuted(w.one, gen::item::kEnchantedBook);
            for (const auto& [e, level] : f.each) loot::set_enchantment(w.one, e, int_of(level, r), f.flag);
            break;
        case ItemModifier::kSetCustomData: {  // CustomData.update: what is left empty is no component
            nbt::Doc was, with;
            base::ByteBuf value;
            constexpr u8 kEmptyTag[] = {nbt::kCompound, nbt::kEnd};
            std::span<const u8> had = value_of(w.one, component::kCustomData);
            if (had.empty()) had = kEmptyTag;
            if (was.parse(had, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
                with.parse(f.bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                break;
            *value.reserve(1) = nbt::kCompound;
            value.commit(value.data + value.len + 1);
            nbt::merge(was.root(), with.root(), value);
            if (value.len > sizeof kEmptyTag) {
                set_value(w.one, component::kCustomData, {value.data, value.len});
            } else {
                item::PatchBuilder patch(w.one.patch());
                patch.remove(component::kCustomData);
                item::PatchId id = 0;
                if (patch.build(id) == item::Verdict::kOk) w.one = ItemStack(w.one.item(), 1, item::sanitized(w.one.item(), id));
            }
            break;
        }
        case ItemModifier::kSetComponents: set_components(f, w); break;
        case ItemModifier::kSmelt: {
            const item::Smelting made = item::smelting(w.one.item());
            if (made.result == 0 || made.count == 0) break;
            const ItemStack result(made.result, 1);
            const i64 n = static_cast<i64>(f.flag ? w.count : 1) * made.count;
            w.one = result;
            w.count = static_cast<i32>(std::min<i64>(n, result.max_stack()));
            break;
        }
        case ItemModifier::kSetDamage: {
            if (!w.one.damageable()) break;
            const i32 most = item::max_damage(w.one);
            const float base = f.flag ? 1.0f - static_cast<float>(item::damage_value(w.one)) / static_cast<float>(most) : 0.0f;
            const float sum = float_of(f.number, r) + base;
            const float left = 1.0f - (sum < 0.0f ? 0.0f : std::min(sum, 1.0f));  // Mth.clamp
            const i32 damage = left == left ? static_cast<i32>(std::floor(left * static_cast<float>(most))) : 0;
            set_number(w.one, component::kDamage, static_cast<u32>(std::clamp(damage, 0, most)));
            break;
        }
        case ItemModifier::kSetValue: set_value(w.one, f.id, f.bytes); break;
        case ItemModifier::kSetStewEffect: {
            if (w.one.item() != gen::item::kSuspiciousStew || f.each.empty()) break;
            const auto& [effect, duration] = f.each[static_cast<usize>(next_int(static_cast<i32>(f.each.size())))];
            u32 ticks = static_cast<u32>(int_of(duration, r));
            if (!gen::effect::kInfo[effect].instantaneous) ticks *= 20;
            // SuspiciousStewEffects.withEffectAdded: the list - a count, then effect and duration each - and one more
            proto::Reader had(value_of(w.one, component::kSuspiciousStewEffects));
            const u32 n = had.remaining() ? had.varint() : 0;
            const std::span<const u8> rest = had.bytes(had.remaining());
            base::ByteBuf value;
            put_number(value, n + 1);
            value.append(rest.data(), rest.size());
            put_number(value, effect);
            put_number(value, ticks);
            set_value(w.one, component::kSuspiciousStewEffects, {value.data, value.len});
            break;
        }
        case ItemModifier::kModifyContents: {  // ContainerComponentManipulator.modifyItems
            std::vector<ItemStack> held;
            if (!stacks_within(w.one, f.id, held)) break;
            for (ItemStack& s : held) {
                if (s.empty()) continue;
                Work in(s);
                apply(f.terms[0], in, ctx);
                s = cut(in);
            }
            if (f.id != component::kBundleContents) {
                put_within(w.one, f.id, held);
                break;
            }
            // BundleContents.copyWithContents: each is put into an empty bundle, as a hand would - on top of the last, what is
            // the same together, and no more than one holds.
            ItemStack bundle = w.one;
            if (!put_within(bundle, f.id, {})) break;
            item::Bundle into;
            into.open(bundle);
            for (ItemStack& s : held) into.insert(s);
            w.one = into.write(bundle);
            break;
        }
        case ItemModifier::kSetLore: {
            const std::vector<std::vector<u8>> lines = changed_lines(f, lines_of(w.one));
            base::ByteBuf value;
            put_number(value, static_cast<u32>(lines.size()));
            for (const std::vector<u8>& line : lines) value.append(line.data(), line.size());
            set_value(w.one, component::kLore, {value.data, value.len});
            break;
        }
        case ItemModifier::kSetPotion: set_potion(w.one, f.id); break;
        case ItemModifier::kSetRandomPotion:
            if (f.any)
                set_potion(w.one, static_cast<u32>(next_int(static_cast<i32>(sreg::kPotionCount))));
            else if (!f.ids.empty())
                set_potion(w.one, f.ids[static_cast<usize>(next_int(static_cast<i32>(f.ids.size())))]);
            break;
        case ItemModifier::kSetRandomDyes: {  // DyedItemColor.applyDyes: "itemStack.copyWithCount(1)"
            const i32 rolls = int_of(f.number, r);
            if (rolls <= 0) break;
            std::vector<u8> dyes(static_cast<usize>(rolls));
            for (u8& dye : dyes) dye = static_cast<u8>(next_int(16));
            w.become(item::with_dyes(w.one, dyes));
            break;
        }
        case ItemModifier::kSetInstrument:  // InstrumentComponent, a Holder: the entry's id and one
            if (!f.ids.empty())
                set_number(w.one, component::kInstrument,
                           f.ids[static_cast<usize>(next_int(static_cast<i32>(f.ids.size())))] + 1u);
            break;
        case ItemModifier::kSetAmplifier:
            set_number(w.one, component::kOminousBottleAmplifier, static_cast<u32>(std::clamp(int_of(f.number, r), 0, 4)));
            break;
        case ItemModifier::kToggleTooltips: {  // TooltipDisplay.withHidden
            proto::Reader had(value_of(w.one, component::kTooltipDisplay));
            const bool none = had.remaining() == 0;
            const u8 hide_all = none ? 0 : had.u8v();
            std::vector<u32> hidden(none ? 0 : had.varint());
            for (u32& type : hidden) type = had.varint();
            for (const auto& [type, shown] : f.each) {
                const auto at = std::find(hidden.begin(), hidden.end(), type);
                if (shown.whole != 0 && at != hidden.end()) hidden.erase(at);
                if (shown.whole == 0 && at == hidden.end()) hidden.push_back(type);
            }
            base::ByteBuf value;
            value.append(&hide_all, 1);
            put_number(value, static_cast<u32>(hidden.size()));
            for (const u32 type : hidden) put_number(value, type);
            set_value(w.one, component::kTooltipDisplay, {value.data, value.len});
            break;
        }
        default: break;
    }
}

// ---------------------------------------------------------------------------- the functions, read

// ComponentSerialization.CODEC
bool text_of(nbt::Tag tag, std::vector<u8>& out, std::string& why) {
    base::ByteBuf text;
    const text::Result made = text::transcode(tag, text);
    if (made == text::Result::kUnsupported) return not_read(why, "One of its text components");
    if (made != text::Result::kOk) return no(why, "Not a text component");
    out.assign(text.data, text.data + text.len);
    return true;
}
// LootContext.EntityTarget, of a text that is resolved for somebody (SetNameFunction.createResolver): a command's context has
// `this` alone; for any other the text stays as it is.
bool resolves_for_nobody(nbt::Tag in, std::string& why) {
    const nbt::Tag tag = in.get("entity");
    if (!tag) return true;
    const std::string who = tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : std::string();
    if (who == "this") return not_read(why, "A text that is resolved for an entity");
    for (const std::string_view other :
         {"attacker", "direct_attacker", "attacking_player", "target_entity", "interacting_entity"})
        if (who == other) return true;
    return no(why, "Unknown entity target '" + who + "'");
}
bool component_of(nbt::Tag tag, u32& out, std::string& why) {
    const std::string name = full_name(tag);
    out = item::find_component(name);
    if (out == item::kNoComponent) return no(why, "Unknown component '" + name + "'");
    return true;
}
bool holder_of(nbt::Tag in, u32& out, std::string& why) {  // ContainerComponentManipulators.CODEC
    const nbt::Tag tag = in.get("component");
    if (!tag) return missing(why, "component");
    return component_of(tag, out, why) && (holds_stacks(out) || no(why, "No items in component"));
}
void keep_tag(nbt::Tag tag, std::vector<u8>& out) {
    const std::span<const u8> payload = tag.bytes();
    out.reserve(payload.size() + 1);
    out.push_back(tag.type);
    out.insert(out.end(), payload.begin(), payload.end());
}

bool typed_modifier(nbt::Tag tag, ItemModifier& out, std::string& why);

// The fields of the one it is, behind its `type`.
bool fields_of(nbt::Tag in, std::string_view type, const std::string& name, ItemModifier& out, std::string& why) {
    using M = ItemModifier;
    const auto options = [&](std::string_view registry, Find find, bool optional) {
        const nbt::Tag tag = in.get("options");
        out.any = !tag;
        if (!tag) return optional || missing(why, "options");
        return entries(tag, registry, find, out.ids, why);
    };
    u32 unused;
    bool cost;
    if (type == "sequence") {
        out.kind = M::kSequence;
        const nbt::Tag functions = in.get("functions");
        if (!functions) return missing(why, "functions");
        if (functions.type != nbt::kList) return typed_modifier(functions, out.terms.emplace_back(), why);
        for (const nbt::Tag t : functions.elements())
            if (!typed_modifier(t, out.terms.emplace_back(), why)) return false;
        return true;
    }
    if (type == "set_count") {
        out.kind = M::kSetCount;
        return number_field(in, "count", true, out.number, why) && boolean(in, "add", false, out.flag, why);
    }
    if (type == "set_item") {
        out.kind = M::kSetItem;
        return entry(in, "item", &find_item, out.id, why) && (out.id != 0 || no(why, "Item must not be minecraft:air"));
    }
    if (type == "enchant_with_levels") {
        out.kind = M::kEnchantWithLevels;
        return number_field(in, "levels", true, out.number, why) && options("minecraft:enchantment", &find_enchantment, true) &&
               boolean(in, "include_additional_cost_component", false, cost, why);
    }
    if (type == "enchant_randomly") {
        out.kind = M::kEnchantRandomly;
        return options("minecraft:enchantment", &find_enchantment, true) && boolean(in, "only_compatible", true, out.flag, why) &&
               boolean(in, "include_additional_cost_component", false, cost, why);
    }
    if (type == "set_enchantments") {
        out.kind = M::kSetEnchantments;
        if (!boolean(in, "add", false, out.flag, why)) return false;
        const nbt::Tag map = in.get("enchantments");
        if (!map) return true;
        if (map.type != nbt::kCompound) return no(why, "Not a map of enchantments");
        for (const nbt::Tag t : map.entries()) {
            std::string key = nbt::to_utf8(t.name());
            if (key.find(':') == std::string::npos) key.insert(0, "minecraft:");
            const i32 id = find_enchantment(key);
            if (id < 0) return no(why, "Unknown enchantment '" + key + "'");
            auto& [e, level] = out.each.emplace_back();
            e = static_cast<u16>(id);
            if (!number_of(t, true, level, why)) return false;
        }
        return true;
    }
    if (type == "set_custom_data") {  // TagParser.LENIENT_CODEC: a compound, or a string of one
        out.kind = M::kSetCustomData;
        const nbt::Tag tag = in.get("tag");
        if (!tag) return missing(why, "tag");
        if (tag.type == nbt::kCompound) return keep_tag(tag, out.bytes), true;
        base::ByteBuf read;
        nbt::SnbtError wrong;
        if (tag.type != nbt::kString || !nbt::read_snbt_fully(nbt::to_utf8(tag.str()), read, wrong) || read.len == 0 ||
            read.data[0] != nbt::kCompound)
            return no(why, "Not a compound tag");
        out.bytes.assign(read.data, read.data + read.len);
        return true;
    }
    if (type == "set_components") {
        out.kind = M::kSetComponents;
        const nbt::Tag tag = in.get("components");
        if (!tag) return missing(why, "components");
        item::PatchId patch = 0;
        const item::Verdict v = item::patch_from_nbt(tag, patch);
        if (patch) item::patches().release(patch);
        if (v == item::Verdict::kUnsupported) return not_read(why, "One of these components");
        if (v != item::Verdict::kOk) return no(why, "Not item components");
        return keep_tag(tag, out.bytes), true;
    }
    if (type == "furnace_smelt") {
        out.kind = M::kSmelt;
        return boolean(in, "use_input_count", true, out.flag, why);
    }
    if (type == "set_damage") {
        out.kind = M::kSetDamage;
        return number_field(in, "damage", false, out.number, why) && boolean(in, "add", false, out.flag, why);
    }
    if (type == "set_name") {
        const nbt::Tag text = in.get("name"), target = in.get("target");
        const std::string to = target ? target.type == nbt::kString ? nbt::to_utf8(target.str()) : std::string() : "custom_name";
        if (to != "custom_name" && to != "item_name") return no(why, "Unknown target '" + to + "' of a name");
        out.kind = text ? M::kSetValue : M::kNothing;  // ("this.name.ifPresent")
        out.id = to == "item_name" ? component::kItemName : component::kCustomName;
        return resolves_for_nobody(in, why) && (!text || text_of(text, out.bytes, why));
    }
    if (type == "set_stew_effect") {
        out.kind = M::kSetStewEffect;
        const nbt::Tag effects = in.get("effects");
        if (!effects) return true;
        if (effects.type != nbt::kList) return no(why, "Not a list of effects");
        for (const nbt::Tag t : effects.elements()) {
            u32 effect;
            if (t.type != nbt::kCompound) return no(why, "Not an effect");
            if (!entry(t, "type", &find_effect, effect, why)) return false;
            for (const auto& [seen, duration] : out.each)
                if (seen == effect) return no(why, "Encountered duplicate mob effect");
            auto& [id, duration] = out.each.emplace_back();
            id = static_cast<u16>(effect);
            if (!number_field(t, "duration", true, duration, why)) return false;
        }
        return true;
    }
    if (type == "filtered") {
        out.kind = M::kFiltered;
        const nbt::Tag filter = in.get("item_filter"), pass = in.get("on_pass"), fail = in.get("on_fail");
        if (!filter) return missing(why, "item_filter");
        out.has_pass = static_cast<bool>(pass);
        return read_item_filter(filter, out.filter, why) && (!pass || read_item_modifier(pass, out.terms.emplace_back(), why)) &&
               (!fail || read_item_modifier(fail, out.terms.emplace_back(), why));
    }
    if (type == "modify_contents") {
        out.kind = M::kModifyContents;
        const nbt::Tag modifier = in.get("modifier");
        return holder_of(in, out.id, why) &&
               (modifier ? read_item_modifier(modifier, out.terms.emplace_back(), why) : missing(why, "modifier"));
    }
    if (type == "limit_count") {
        out.kind = M::kLimitCount;
        const nbt::Tag limit = in.get("limit");
        if (!limit) return missing(why, "limit");
        if (limit.type != nbt::kCompound) return no(why, "Not a limit");
        const nbt::Tag least = limit.get("min"), most = limit.get("max");
        out.has_least = static_cast<bool>(least), out.has_most = static_cast<bool>(most);
        return (!least || number_of(least, true, out.bounds.emplace_back(), why)) &&
               (!most || number_of(most, true, out.bounds.emplace_back(), why));
    }
    if (type == "set_lore") {
        out.kind = M::kSetLore;
        const nbt::Tag lore = in.get("lore");
        if (!lore) return missing(why, "lore");
        if (lore.type != nbt::kList || lore.size() > static_cast<u32>(kMostLines))
            return no(why, "Not a list of up to 256 texts");
        for (const nbt::Tag t : lore.elements())
            if (!text_of(t, out.lines.emplace_back(), why)) return false;
        const nbt::Tag mode = in.get("mode");
        if (!mode) return missing(why, "mode");
        constexpr std::string_view kModes[] = {"replace_all", "replace_section", "insert", "append"};
        const i32 which = mode.type == nbt::kString ? index_of(kModes, mode.str()) : -1;
        if (which < 0) return no(why, "Unknown mode of a list");
        out.mode = static_cast<M::ListMode>(which);
        if (out.mode == M::kReplaceSection || out.mode == M::kInsert)
            if (!at_least_nought(in, "offset", out.offset, why)) return false;
        if (out.mode == M::kReplaceSection && !at_least_nought(in, "size", out.size, why)) return false;
        if (out.size > kMostLines) return no(why, "Size value too large: " + std::to_string(out.size) + ", max size is 256");
        return resolves_for_nobody(in, why);
    }
    if (type == "set_potion") {
        out.kind = M::kSetPotion;
        return entry(in, "id", &find_potion, out.id, why);
    }
    if (type == "set_random_potion") {
        out.kind = M::kSetRandomPotion;
        return options("minecraft:potion", &find_potion, true);
    }
    if (type == "set_random_dyes") {
        out.kind = M::kSetRandomDyes;
        if (!number_field(in, "number_of_dyes", true, out.number, why)) return false;
        out.rounds = std::max<i64>(out.number.most, 0);
        return out.number.most <= kMostRounds || not_read(why, "A mixture of more than 65536 dyes");
    }
    if (type == "set_instrument") {
        out.kind = M::kSetInstrument;
        return options("minecraft:instrument", &find_instrument, false);
    }
    if (type == "set_ominous_bottle_amplifier") {
        out.kind = M::kSetAmplifier;
        return number_field(in, "amplifier", true, out.number, why);
    }
    if (type == "discard") {
        out.kind = M::kDiscard;
        return true;
    }
    if (type == "toggle_tooltips") {
        out.kind = M::kToggleTooltips;
        const nbt::Tag toggles = in.get("toggles");
        if (toggles.type != nbt::kCompound) return missing(why, "toggles");
        for (const nbt::Tag t : toggles.entries()) {
            const std::string key = nbt::to_utf8(t.name());
            const u32 id = item::find_component(key);
            if (id == item::kNoComponent) return no(why, "Unknown component '" + key + "'");
            if (!t.numeric()) return no(why, "Not a boolean: " + key);
            auto& [which, shown] = out.each.emplace_back();
            which = static_cast<u16>(id);
            shown.whole = t.as_bool();
        }
        return true;
    }
    if (type == "set_loot_table") {
        out.kind = M::kSetValue;
        out.id = component::kContainerLoot;
        const nbt::Tag table = in.get("loot_table_id"), seed = in.get("seed");
        if (!table) return missing(why, "loot_table_id");
        if (seed && !seed.numeric()) return no(why, "Not a number: seed");
        // (Every table of the jar is one; those that are known here by name are what fills a container and what dresses a mob.)
        const std::string its = full_name(table);
        if (loot::chest_table(its) < 0 && loot::named_table(its) == 0) return not_read(why, "The loot table '" + its + "'");
        base::ByteBuf tag, value;
        nbt::Writer w(tag);
        w.root(nbt::kCompound);
        w.put_string("loot_table", its);
        w.put_long("seed", seed ? seed.as_long() : 0);
        w.end_compound();
        nbt::Doc doc;
        if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
            item::value_from_nbt(out.id, doc.root(), value) != item::Verdict::kOk)
            return no(why, "Not a loot table");
        out.bytes.assign(value.data, value.data + value.len);
        return true;
    }
    // ---- what goes by a parameter a command's context does not have: ATTACKING_ENTITY, TOOL, EXPLOSION_RADIUS, BLOCK_STATE
    if (type == "explosion_decay") return true;
    if (type == "enchanted_count_increase")
        return entry(in, "enchantment", &find_enchantment, unused, why) && number_field(in, "count", false, out.number, why);
    if (type == "apply_bonus") {
        const std::string formula = full_name(in.get("formula"));
        const std::string_view plain = plain_name(formula);
        if (plain != "binomial_with_bonus_count" && plain != "ore_drops" && plain != "uniform_bonus_count")
            return no(why, "Unknown formula '" + formula + "'");
        return entry(in, "enchantment", &find_enchantment, unused, why);
    }
    return not_read(why, "The item modifier '" + name + "'");
}

// ContainerComponentManipulator: no component holds more stacks than ChargedProjectiles.MAX_SIZE.
constexpr i64 kMostWithin = 1024;
constexpr i64 kManyRounds = i64{1} << 40;  // (as good as any more: a sum of them stays a number)

i64 rounds_of(const ItemModifier& f) {
    i64 n = f.rounds + f.number.rounds;
    for (const LootNumber& b : f.bounds) n += b.rounds;
    for (const auto& [id, number] : f.each) n += number.rounds;
    for (const ItemModifier& t : f.terms) n += t.rounds;
    return std::min(f.kind == ItemModifier::kModifyContents ? n * kMostWithin : n, kManyRounds);
}

// LootItemFunctions.TYPED_CODEC: what a list of them holds - itself no list.
bool typed_modifier(nbt::Tag tag, ItemModifier& out, std::string& why) {
    if (tag.type == nbt::kString) return no(why, "Unknown item modifier '" + full_name(tag) + "'");
    if (tag.type != nbt::kCompound) return no(why, "Not an item modifier");
    if (!tag.get("type")) return missing(why, "type");
    const std::string name = full_name(tag.get("type"));
    if (const nbt::Tag condition = tag.get("condition"))
        if (!condition_of(condition, out.condition.emplace_back(), why)) return false;
    if (!fields_of(tag, plain_name(name), name, out, why)) return false;
    out.rounds = rounds_of(out);
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------- the interface

bool ItemFilter::test(const ItemStack& stack, i32 count) const {
    if (!any_item && !std::binary_search(items.begin(), items.end(), static_cast<u16>(stack.item()))) return false;
    if ((has_least && count < least) || (has_most && count > most)) return false;
    for (const auto& [type, want] : components) {
        if (stack.empty()) return false;  // (ItemStack.EMPTY has none)
        const item::Patches::Found has = item::effective(stack, type);
        if (has.state != State::kSet || !std::equal(has.value.begin(), has.value.end(), want.begin(), want.end())) return false;
    }
    return true;
}

bool read_item_filter(nbt::Tag tag, ItemFilter& out, std::string& why) {
    if (tag.type != nbt::kCompound) return no(why, "Not an item filter");
    if (const nbt::Tag items = tag.get("items")) {
        out.any_item = false;
        if (!entries(items, "minecraft:item", &find_item, out.items, why)) return false;
        std::sort(out.items.begin(), out.items.end());
    }
    if (const nbt::Tag count = tag.get("count")) {
        const nbt::Tag least = count.type == nbt::kCompound ? count.get("min") : count;
        const nbt::Tag most = count.type == nbt::kCompound ? count.get("max") : count;
        if ((least && !least.numeric()) || (most && !most.numeric())) return no(why, "Not a range of numbers: count");
        if (least) out.has_least = true, out.least = least.as_int();
        if (most) out.has_most = true, out.most = most.as_int();
        if (least && most && out.least > out.most) return no(why, "Swapped bounds in range: count");
    }
    if (const nbt::Tag exact = tag.get("components")) {
        if (exact.type != nbt::kCompound) return no(why, "Not a map of components");
        for (const nbt::Tag t : exact.entries()) {
            const std::string key = nbt::to_utf8(t.name());
            const u32 type = item::find_component(key);
            if (type == item::kNoComponent || item::transient(type)) return no(why, "Unknown component '" + key + "'");
            base::ByteBuf value;
            const item::Verdict v = item::has_codec(type) ? item::value_from_nbt(type, t, value) : item::Verdict::kUnsupported;
            if (v == item::Verdict::kUnsupported) return not_read(why, "The component '" + key + "'");
            if (v != item::Verdict::kOk) return no(why, "Not a value of the component '" + key + "'");
            out.components.emplace_back(static_cast<u16>(type), std::vector<u8>(value.data, value.data + value.len));
        }
    }
    if (const nbt::Tag partial = tag.get("predicates")) {
        if (partial.type != nbt::kCompound) return no(why, "Not a map of predicates");
        if (partial.size() != 0) return not_read(why, "A predicate of a component");
    }
    return true;
}

bool read_item_modifier(nbt::Tag tag, ItemModifier& out, std::string& why) {
    if (tag.type == nbt::kList) {  // SequenceFunction.INLINE_CODEC
        out.kind = ItemModifier::kSequence;
        for (const nbt::Tag t : tag.elements())
            if (!typed_modifier(t, out.terms.emplace_back(), why)) return false;
        out.rounds = rounds_of(out);
        return true;
    }
    return typed_modifier(tag, out, why);
}

ItemStack modified(const ItemModifier& how, const ItemStack& stack, const ModifierContext& ctx) {
    Work w(stack);
    apply(how, w, ctx);
    return cut(w);
}

bool holds_stacks(u32 type) {
    return type == component::kContainer || type == component::kBundleContents || type == component::kChargedProjectiles;
}

bool stacks_within(const ItemStack& stack, u32 type, std::vector<ItemStack>& out) {
    out.clear();
    if (stack.empty()) return false;
    const item::Patches::Found held = item::effective(stack, type);
    if (held.state != State::kSet) return false;
    std::vector<item::Contained> all;
    item::contained(type, held.value, all);
    for (const item::Contained& c : all) {
        if (type == component::kContainer) out.resize(c.slot);  // (the empty places before it)
        out.push_back(item::stack_of(c));
    }
    return true;
}

bool put_within(ItemStack& stack, u32 type, const std::vector<ItemStack>& items, i32 pick) {
    if (stack.empty()) return false;
    usize n = items.size();
    const bool places = type == component::kContainer;
    if (places) {
        while (n > 0 && items[n - 1].empty()) --n;
    } else {
        n = static_cast<usize>(std::count_if(items.begin(), items.end(), [](const ItemStack& s) { return !s.empty(); }));
    }
    base::ByteBuf value, read;
    put_number(value, static_cast<u32>(n));
    for (usize i = 0, put = 0; put < n; ++i) {
        if (!places && items[i].empty()) continue;
        ++put;
        if (places) {
            const u8 present = items[i].empty() ? 0 : 1;
            value.append(&present, 1);
            if (!present) continue;
        }
        item::put_template(value, items[i]);
        if (value.len > item::kMaxPatchBytes) return false;  // (each may be as large as all of them may be together)
    }
    if (item::check_value(type, {value.data, value.len}, read, item::Known::kAll) != item::Verdict::kOk) return false;
    item::PatchBuilder patch(stack.patch());
    patch.set(type, {value.data, value.len});
    item::PatchId id = 0;
    if (patch.build(id) != item::Verdict::kOk) return false;
    stack = ItemStack(stack.item(), stack.count(), item::sanitized(stack.item(), id));
    if (type == component::kBundleContents && pick >= 0 && static_cast<usize>(pick) < n && pick < ItemStack::kMaxBundlePick)
        stack.set_bundle_pick(pick);
    return true;
}

}  // namespace server
