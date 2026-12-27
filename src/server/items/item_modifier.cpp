// SPDX-License-Identifier: GPL-3.0-or-later
// A loot modifier that was written out, read and carried out (server/items/item_modifier.hpp). From the 26.3 jar, each case by
// its class: all of LootItemFunctions -
//   LootItemConditionalFunction (one `condition`), SequenceFunction (INLINE_CODEC: a list), ApplyBonusCount and its formulas,
//   CopyComponentsFunction, CopyCustomDataFunction, CopyNameFunction, SetContainerContents, SetAttributesFunction,
//   SetCustomModelDataFunction, SetFireworksFunction ...; ListOperation; ContainerComponentManipulator; EnchantmentHelper.
//
// A stack is worked on as one of it and a count beside it: a function may count to where no stack goes, or to less than nought,
// and the next one goes on from there. What has no count is none to any function but those that count (ItemStack.isEmpty):
// vanilla's setters write what they set into it all the same, which shows if a later function counts it back. Here it does not.
#include "server/items/item_modifier.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>

#include "item/bundle.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/recipes.hpp"
#include "item/tool.hpp"
#include "nbt/edit.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "proto/entity_codec.hpp"
#include "server/commands/command.hpp"
#include "server/items/jar_loot.hpp"
#include "text/component.hpp"
#include "world/block.hpp"
#include "worldgen/locate.hpp"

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

constexpr i32 kMostRounds = 65536;  // SetRandomDyesFunction draws a dye as often as it is told to
constexpr usize kMostLines = 256;   // ItemLore.MAX_LINES
constexpr usize kMostExplosions = 256, kMostPages = 100;
constexpr usize kMostData = 8u << 20;  // what CUSTOM_DATA may weigh on the way (nbt::Tree::weight): a patch is a mebibyte
constexpr usize kAnyMany = 1 << 20;    // (ListOperation.UNLIMITED_CODEC: what a patch holds is the end of it)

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
// ...as a function asks a stack in the making: "getComponents() { return !this.isEmpty() ? this.components : EMPTY; }". So one
// that has no count - and may get one from the next function - has nothing on it for who asks, and keeps what is set on it all
// the same
// ("set(type, value) { return this.components.set(type, value); }").
std::span<const u8> value_of(const LootStack& w, u32 type) { return w.empty() ? std::span<const u8>{} : value_of(w.one, type); }

// ItemStack.transmuteCopy: the same stack of another item.
ItemStack transmuted(const ItemStack& s, u32 item) {
    item::PatchId patch = s.patch();
    if (patch) item::patches().retain(patch);
    return ItemStack(item, s.count(), item::sanitized(item, patch));
}

// PotionContents.withPotion: the potion, and all else that was in it.
void set_potion(LootStack& w, u32 potion) {
    const std::span<const u8> had = value_of(w, component::kPotionContents);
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
    set_value(w.one, component::kPotionContents, {value.data, value.len});
}

void remove_component(ItemStack& s, u32 type) {  // ItemStack.set(type, null)
    if (s.empty()) return;
    item::PatchBuilder patch(s.patch());
    patch.remove(type);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), item::sanitized(s.item(), id));
}
void put_text(base::ByteBuf& out, std::string_view s) { out.commit(proto::put_str(out.reserve(s.size() + 16), s)); }
void put_bytes(base::ByteBuf& out, std::span<const u8> bytes) { out.append(bytes.data(), bytes.size()); }
void put_u8(base::ByteBuf& out, u8 v) { out.append(&v, 1); }

// ---- the lists a component holds, each of its elements as the bytes it is
constexpr u32 kAnyLength = ~0u;
void pass_text(proto::Reader& in) {  // a text component: a tag, its type first
    nbt::Doc doc;
    if (doc.parse({in.p, in.remaining()}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
        in.ok = false;
    else
        in.bytes(doc.size());
}
void pass_page(proto::Reader& in) {  // Filterable of a string
    in.str(kAnyLength);
    if (in.u8v()) in.str(kAnyLength);
}
void pass_written_page(proto::Reader& in) {
    pass_text(in);
    if (in.u8v()) pass_text(in);
}
void pass_explosion(proto::Reader& in) {
    in.varint();
    for (int list = 0; list < 2; ++list) in.bytes(in.varint() * 4);
    in.u8v(), in.u8v();
}
using Values = std::vector<std::vector<u8>>;
Values take_list(proto::Reader& in, void (*pass)(proto::Reader&)) {
    Values out;
    for (u32 n = in.varint(); n > 0 && in.ok; --n) {
        const u8* const from = in.p;
        pass(in);
        if (in.ok) out.emplace_back(from, in.p);
    }
    return out;
}
void put_list(base::ByteBuf& out, const Values& values) {
    put_number(out, static_cast<u32>(values.size()));
    for (const std::vector<u8>& v : values) put_bytes(out, v);
}

// ListOperation.apply, for no more than `most`: what goes wrong leaves what was there.
Values laid_over(const ItemModifier::Listed& how, Values was, const Values& now, usize most) {
    using L = ItemModifier::Listed;
    if (how.mode == L::kReplaceAll) return now;
    const usize had = was.size();
    const usize at = how.mode == L::kAppend ? had : static_cast<usize>(how.offset);
    if (at > had) return was;
    usize resume = at;
    if (how.mode == L::kReplaceSection) resume = std::min(had, at + (how.size >= 0 ? static_cast<usize>(how.size) : now.size()));
    if (at + now.size() + (had - resume) > most) return was;
    was.erase(was.begin() + static_cast<std::ptrdiff_t>(at), was.begin() + static_cast<std::ptrdiff_t>(resume));
    was.insert(was.begin() + static_cast<std::ptrdiff_t>(at), now.begin(), now.end());
    return was;
}

// ---------------------------------------------------------------------------- the functions

void set_components(const ItemModifier& f, LootStack& w) {  // ItemStack.applyComponentsAndValidate
    nbt::Doc doc;
    item::PatchId given = 0;
    if (w.one.empty() || doc.parse(f.bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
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
    // validateStrict: what is not right is as it was ("restorePatch"). (Of a stack that has no count nothing is wrong.)
    u32 held, most;
    if (!w.empty() && (now.damageable_and_stackable() || !item::contained_sizes_fit(now, held, most) ||
                       w.count > static_cast<i32>(now.max_stack())))
        return;
    w.one = std::move(now);
}

// "container.copyWithContents(stacks)", into the stack: a bundle takes each as a hand would put it in - on top of the last, what
// is the same together, and no more than one holds.
void put_contents(ItemStack& s, u32 type, const std::vector<ItemStack>& stacks) {
    if (type != component::kBundleContents) {
        put_within(s, type, stacks);
        return;
    }
    ItemStack bundle = s;
    if (!put_within(bundle, type, {})) return;
    item::Bundle into;
    into.open(bundle);
    for (ItemStack stack : stacks) into.insert(stack);
    s = into.write(bundle);
}

// A text that is resolved for somebody, if it is to be (SetNameFunction.createResolver).
std::vector<u8> resolved(const ItemModifier& f, std::vector<u8> text, LootContext& ctx) {
    const u32 who = f.for_target ? ctx.of(f.target) : LootLevel::kNobody;
    if (who != LootLevel::kNobody) ctx.level.resolve(who, text);
    return text;
}

void copy_components(const ItemModifier& f, LootStack& w, LootContext& ctx) {
    // (Of a block entity: "itemStack.applyComponents(sourceComponents.filter(bakedPredicate))"; of the others each by its type.)
    if (w.one.empty()) return;
    const u32 who = f.source == ItemModifier::kOfEntity ? ctx.of(f.target) : LootLevel::kNobody;
    if ((f.source == ItemModifier::kOfEntity && who == LootLevel::kNobody) ||
        (f.source == ItemModifier::kOfBlock && !ctx.has_entity) || (f.source == ItemModifier::kOfTool && !ctx.tool))
        return;
    base::ByteBuf value;
    item::PatchBuilder patch(w.one.patch());
    const auto copy = [&](u32 type) {
        if (std::find(f.without.begin(), f.without.end(), type) != f.without.end()) return;
        value.clear();
        std::span<const u8> has;
        const bool there = f.source == ItemModifier::kOfTool    ? StackComponents(*ctx.tool).get(type, value, has)
                           : f.source == ItemModifier::kOfBlock ? ctx.level.block_component(ctx.block, type, value)
                                                                : ctx.level.entity_component(who, type, value);
        if (there) patch.set(type, f.source == ItemModifier::kOfTool ? has : std::span<const u8>(value.data, value.len));
    };
    if (f.any)
        for (u32 type = 0; type < component::kCount; ++type) copy(type);
    else
        for (const u16 type : f.ids) copy(type);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) w.one = ItemStack(w.one.item(), 1, item::sanitized(w.one.item(), id));
}

// CopyCustomDataFunction: "sourceTag = source.get(context); if (sourceTag == null) return stack; ... operations.forEach(op ->
// op.apply(result, sourceTag))".
void copy_data(const ItemModifier& f, LootStack& w, LootContext& ctx) {
    const bool stored = f.source == ItemModifier::kOfStorage;
    base::ByteBuf source;
    const u32 who = ctx.of(f.target);
    if (f.source == ItemModifier::kOfBlock ? !ctx.has_entity || !ctx.level.block_tag(ctx.block, source)
                                           : !stored && (who == LootLevel::kNobody || !ctx.level.entity_tag(who, source)))
        return;
    constexpr u8 kEmptyTag[] = {nbt::kCompound, nbt::kEnd};
    std::span<const u8> had = value_of(w, component::kCustomData);
    nbt::Doc from, to;
    if ((!stored && from.parse({source.data, source.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) ||
        to.parse(had.empty() ? std::span<const u8>(kEmptyTag) : had, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
        return;
    usize weighs = 0;
    nbt::Tree data(to.root(), weighs);
    bool any = false;
    for (const ItemModifier::Copy& c : f.copies) {
        std::vector<nbt::Tag> found;
        // ("sourceTags = sourcePath.get(source); if (!sourceTags.isEmpty()) op.merge(target.get(), targetPath, sourceTags)", and
        // what a path throws is caught, and that one operation is not done.)
        base::ByteBuf part;
        nbt::Doc parts;
        if (stored) {  // (what the path names of a storage is copied out, and no more)
            if (!ctx.level.storage(f.name, c.from, part) ||
                parts.parse({part.data, part.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                continue;
            for (const nbt::Tag t : parts.root().elements()) found.push_back(t);
        } else {
            std::string_view missing;
            u64 tags = ctx.level.work->tags();
            nbt::find(c.from, from.root(), found, missing, &tags);
            ctx.level.work->paid_to(tags);
        }
        if (found.empty()) continue;
        any = true;
        usize bytes = 0;
        for (const nbt::Tag t : found) bytes += t.bytes().size();
        if (c.op == ItemModifier::Copy::kMerge) {  // (all of them over each there is: nothing need grow for that to be much)
            std::vector<nbt::Spot> over;
            std::deque<nbt::Tree> loose;
            std::string_view missing;
            u64 tags = ctx.level.work->tags();
            nbt::find(c.to, data, over, loose, missing, &tags);
            ctx.level.work->paid_to(tags);
            bytes *= std::max<usize>(over.size(), 1);
        }
        if (!ctx.pay(cost::of_bytes(bytes))) return;
        // It grows by no more than there is left to pay, and than comes near what a stack may hold.
        const usize before = weighs;
        nbt::Edit edit;
        edit.begin(data, weighs, std::min(kMostData, weighs + static_cast<usize>(ctx.level.work->left) * 16));
        switch (c.op) {
            case ItemModifier::Copy::kReplace: edit.set(c.to, found.back()); break;
            case ItemModifier::Copy::kAppend: edit.insert(c.to, -1, found); break;
            case ItemModifier::Copy::kMerge: edit.merge(c.to, found); break;
        }
        weighs = edit.weighs();
        if (edit.fault() == nbt::Edit::Fault::kTooLarge) return ctx.stop();
        if (weighs > before && !ctx.pay(cost::of_bytes(weighs - before))) return;
    }
    if (!any || !ctx.pay(cost::of_bytes(weighs))) return;
    base::ByteBuf made;
    *made.reserve(1) = nbt::kCompound;
    ++made.len;
    data.write(made);
    if (made.len <= sizeof kEmptyTag)  // CustomData.set: an empty tag is no component
        remove_component(w.one, component::kCustomData);
    else
        set_value(w.one, component::kCustomData, {made.data, made.len});
}

// CopyBlockState: "itemStack.update(BLOCK_STATE, EMPTY, c -> for (property : properties) if (state.hasProperty(property)) c =
// c.with(property, state))"
void copy_state(const ItemModifier& f, LootStack& w, world::BlockState state) {
    std::map<std::string, std::string, std::less<>> kept;
    proto::Reader had(value_of(w, component::kBlockState));
    if (had.remaining() != 0)
        for (u32 n = had.varint(); n > 0 && had.ok; --n) {
            const std::string key(had.str(kAnyLength));
            kept[key] = std::string(had.str(kAnyLength));
        }
    const u32 block = world::block_of(state), offset = state - world::block_info(block).first_state;
    for (const std::string& name : f.names)
        for (u32 i = 0, n = world::block_property_count(block); i < n; ++i) {
            const world::BlockProperty p = world::block_property(block, i);
            if (p.name != name) continue;
            // (A Property is another where its values are others: the one of the function's block, by its name.)
            bool same = block == f.id;
            for (u32 k = 0, m = world::block_property_count(f.id); k < m && !same; ++k) {
                const world::BlockProperty q = world::block_property(f.id, k);
                same = q.name == name && std::equal(p.values.begin(), p.values.end(), q.values.begin(), q.values.end());
            }
            if (same) kept[name] = std::string(p.values[offset / p.stride % p.values.size()]);
        }
    base::ByteBuf value;
    put_number(value, static_cast<u32>(kept.size()));
    for (const auto& [key, v] : kept) put_text(value, key), put_text(value, v);
    set_value(w.one, component::kBlockState, {value.data, value.len});
}

// SetAttributesFunction.updateModifiers: "ItemAttributeModifiers.withModifierAdded(attribute, new AttributeModifier(id, amount,
// operation), slot)", one after the other - each in the place of any of the same attribute and id, and behind the rest.
void set_attributes(const ItemModifier& f, LootStack& w, LootContext& ctx) {
    struct Entry {
        u32 attribute;
        std::string id;
        std::vector<u8> bytes;
    };
    std::vector<Entry> all;
    if (!f.flag) {
        proto::Reader had(value_of(w, component::kAttributeModifiers));
        if (had.remaining() != 0)
            for (u32 n = had.varint(); n > 0 && had.ok; --n) {
                const u8* const from = had.p;
                Entry e;
                e.attribute = had.varint();
                e.id = had.str(kAnyLength);
                had.f64(), had.varint(), had.varint();
                if (had.varint() == 2) pass_text(had);
                e.bytes.assign(from, had.p);
                all.push_back(std::move(e));
            }
    }
    for (const ItemModifier::Attribute& m : f.attributes) {
        const u8 slot = m.slots[static_cast<usize>(ctx.next_int(static_cast<i32>(m.slots.size())))];  // Util.getRandom
        const double amount = static_cast<double>(float_of(m.amount, ctx));
        std::erase_if(all, [&](const Entry& e) { return e.attribute == m.attribute && e.id == m.id; });
        base::ByteBuf b;
        put_number(b, m.attribute);
        put_text(b, m.id);
        b.commit(proto::put_f64(b.reserve(8), amount));
        put_number(b, m.operation), put_number(b, slot), put_number(b, 0);  // Display.DEFAULT
        all.push_back({m.attribute, m.id, {b.data, b.data + b.len}});
    }
    base::ByteBuf value;
    put_number(value, static_cast<u32>(all.size()));
    for (const Entry& e : all) put_bytes(value, e.bytes);
    set_value(w.one, component::kAttributeModifiers, {value.data, value.len});
}

void set_model_data(const ItemModifier& f, LootStack& w, LootContext& ctx) {
    proto::Reader had(value_of(w, component::kCustomModelData));
    const bool none = had.remaining() == 0;
    base::ByteBuf value;
    for (usize i = 0; i < 4; ++i) {  // floats, flags, strings, colors
        void (*const pass)(proto::Reader&) = i == 1   ? [](proto::Reader& in) { in.u8v(); }
                                             : i == 2 ? [](proto::Reader& in) { in.str(kAnyLength); }
                                                      : [](proto::Reader& in) { in.be32(); };
        Values was = none ? Values{} : take_list(had, pass);
        const ItemModifier::Listed& how = f.list[i];
        if (how.there) {
            Values now = how.values;
            for (const LootNumber& n : how.numbers) {
                u8 b[4];
                proto::put_be32(b, i == 0 ? std::bit_cast<u32>(float_of(n, ctx)) : static_cast<u32>(int_of(n, ctx)));
                now.emplace_back(b, b + 4);
            }
            was = laid_over(how, std::move(was), now, kAnyMany);
        }
        put_list(value, was);
    }
    set_value(w.one, component::kCustomModelData, {value.data, value.len});
}

// WrittenBookContent, taken apart: what its cover says, its pages, and whether they are resolved.
struct Written {
    std::vector<u8> title{0, 0};  // a Filterable: a string, and what a filter left of it
    std::string author;
    u32 generation = 0;
    Values pages;
    bool resolved = true;  // (EMPTY's)

    explicit Written(const LootStack& w) {
        proto::Reader in(value_of(w, component::kWrittenBookContent));
        if (in.remaining() == 0) return;
        const u8* const from = in.p;
        pass_page(in);
        title.assign(from, in.p);
        author = in.str(kAnyLength);
        generation = in.varint();
        pages = take_list(in, &pass_written_page);
        resolved = in.u8v() != 0;
    }
    void put(ItemStack& s) const {
        base::ByteBuf value;
        put_bytes(value, title);
        put_text(value, author);
        put_number(value, generation);
        put_list(value, pages);
        put_u8(value, resolved);
        set_value(s, component::kWrittenBookContent, {value.data, value.len});
    }
};

i32 java_round(float v) {  // Math.round(float)
    const double r = std::floor(static_cast<double>(v) + 0.5);
    return v != v ? 0 : r >= 2147483647.0 ? INT32_MAX : r <= -2147483648.0 ? INT32_MIN : static_cast<i32>(r);
}

// What carrying one out costs beside the numbers, draws and stacks it asks for, which are paid where they are had: by what is
// written in it, and by what the stack has that is read, and written anew with every change of it.
i64 price_of(const ItemModifier& f, const LootStack& w) {
    using M = ItemModifier;
    const auto listed = [&](u32 type) {  // how many are in the list the component is, or begins with
        proto::Reader in(value_of(w, type));
        return in.remaining() ? static_cast<i64>(in.varint()) : 0;
    };
    const auto bytes = [&](u32 type) { return static_cast<i64>(value_of(w, type).size()); };
    const i64 dress = cost::kDress + cost::of_bytes(item::patch_bytes(w.one));
    switch (f.kind) {
        case M::kSequence:
        case M::kNamed:
        case M::kSetCount:
        case M::kLimitCount:
        case M::kExplosionDecay:
        case M::kApplyBonus:
        case M::kFiltered:
        case M::kDiscard: return 1;
        case M::kEnchantedCountIncrease: return 8;
        case M::kSetEnchantments: return 1 + static_cast<i64>(f.each.size()) * dress;
        case M::kEnchantWithLevels: return 2 * dress + f.weight;  // (all of those there are, and a patch for each it chose)
        case M::kSetLore: return dress + f.weight + cost::kElement * listed(component::kLore);
        case M::kSetWritableBookPages: return dress + f.weight + cost::kElement * listed(component::kWritableBookContent);
        // (each of those there are held against each that comes)
        case M::kSetAttributes:
            return dress + f.weight +
                   listed(component::kAttributeModifiers) * (cost::kElement + static_cast<i64>(f.attributes.size() / 8));
        // ...and of those whose lists stand behind something else, by how long they are
        case M::kSetBookCover:
        case M::kSetWrittenBookPages: return dress + f.weight + bytes(component::kWrittenBookContent) / 2;
        case M::kSetFireworks: return dress + f.weight + bytes(component::kFireworks) / 2;
        case M::kSetCustomModelData: return dress + f.weight + bytes(component::kCustomModelData) / 2;
        default: return dress + f.weight;
    }
}

void run(const ItemModifier& f, LootStack& w, LootContext& ctx) {
    using M = ItemModifier;
    if (!ctx.pay(price_of(f, w))) return;
    switch (f.kind) {
        case M::kSequence:
            for (const M& each : f.terms) apply_modifier(each, w, ctx);
            return;
        case M::kNamed: {
            const M* const of =
                ctx.names < LootContext::kMostNames && ctx.pay(cost::kName) ? named_modifier(ctx.level.packs(), f.name) : nullptr;
            if (!of) return;
            ++ctx.names;
            apply_modifier(*of, w, ctx);
            --ctx.names;
            return;
        }
        case M::kSetCount: w.count = java_add(f.flag ? w.shown() : 0, int_of(f.number, ctx)); return;
        case M::kLimitCount: {  // IntLimit.clamp
            const i32 n = w.shown();
            usize at = 0;
            const i32 least = f.has_least ? int_of(f.bounds[at++], ctx) : INT32_MIN;
            const i32 most = f.has_most ? int_of(f.bounds[at], ctx) : INT32_MAX;
            w.count = std::min(std::max(n, least), most);  // Mth.clamp: of ends that cross, the upper one
            return;
        }
        case M::kExplosionDecay: {  // each of the stack by itself
            if (!ctx.explosion_radius) return;
            const float probability = 1.0f / *ctx.explosion_radius;
            i32 left = 0;
            for (i32 i = 0, n = w.shown(); i < n && ctx.pay(); ++i) left += ctx.next_float() <= probability;
            w.count = left;
            return;
        }
        case M::kApplyBonus: {
            if (!ctx.tool) return;
            const i32 level = static_cast<i32>(ctx.tool->enchantment_level(f.id));
            i32 count = w.shown();
            if (f.formula == M::kOreDrops) {
                if (level > 0) count = java_mul(count, std::max(ctx.next_int(level + 2) - 1, 0) + 1);
            } else if (f.formula == M::kUniformBonus) {
                const i32 bound = java_add(java_mul(f.extra, level), 1);
                if (bound <= 0) {  // ("random.nextInt(bound)": an exception, and an error of who asked)
                    ctx.stop();
                    return;
                }
                count = java_add(count, ctx.next_int(bound));
            } else {
                for (i32 i = 0, n = java_add(level, f.extra); i < n && ctx.pay(); ++i)
                    count = java_add(count, ctx.next_float() < f.probability);
            }
            w.count = count;
            return;
        }
        case M::kEnchantedCountIncrease: {
            const u32 who = ctx.of(LootTarget::kAttacker);
            const i32 level = who == LootLevel::kNobody ? 0 : enchantment_level_of(ctx.level, who, f.id);
            if (level == 0) return;
            const float addition = static_cast<float>(level) * float_of(f.number, ctx);
            w.count = java_add(w.shown(), java_round(addition));                    // grow
            if (f.extra > 0 && !w.empty() && w.count > f.extra) w.count = f.extra;  // limitSize
            return;
        }
        case M::kFiltered: {
            const bool passes = f.filter.test(w.empty() ? ItemStack() : w.one, w.shown(), ctx.level.work);
            const usize fail = f.has_pass ? 1 : 0;
            if (passes ? f.has_pass : f.terms.size() > fail) apply_modifier(f.terms[passes ? 0 : fail], w, ctx);
            return;
        }
        case M::kDiscard: w.one = {}, w.count = 0; return;
        default: break;
    }
    // "if (itemStack.isEmpty()) return itemStack", which five of them ask; every other draws what it draws, and sets what it
    // sets.
    const bool nothing = w.empty();
    if (nothing && (f.kind == M::kExplorationMap || f.kind == M::kModifyContents || f.kind == M::kSetContents ||
                    f.kind == M::kSetLootTable || f.kind == M::kSmelt))
        return;
    const u32 item = nothing ? 0 : w.one.item();  // getItem: AIR, of what is empty
    const auto one_of = [&](const std::vector<u16>& ids) {
        return ids[static_cast<usize>(ctx.next_int(static_cast<i32>(ids.size())))];
    };
    switch (f.kind) {
        case M::kSetItem:  // (transmuteCopy of what is empty: ItemStack.EMPTY)
            w.one = nothing ? ItemStack() : transmuted(w.one, f.id);
            if (nothing) w.count = 0;
            break;
        case M::kEnchantWithLevels: {  // EnchantmentHelper.enchantItem
            const i32 cost = int_of(f.number, ctx);
            std::vector<u16> all;
            if (f.any)
                reg::each(reg::registries[reg::enchantment::kRegistry], [&](u32 e) { all.push_back(static_cast<u16>(e)); });
            proto::Reader enchantable(value_of(w, component::kEnchantable));
            const u32 value = enchantable.remaining() ? enchantable.varint() : 0;
            loot::Chosen chosen[loot::kMostChosen];
            const u32 n = loot::select_enchantments(ctx.draws, item, value, cost, f.any ? all : f.ids, chosen);
            if (item == gen::item::kBook) w.become(ItemStack(gen::item::kEnchantedBook, 1));
            for (u32 i = 0; i < n; ++i) loot::enchant_stack(w.one, chosen[i].enchantment, chosen[i].level);
            if (f.priced && ctx.priced && !w.empty() && cost > 0)
                set_number(w.one, component::kAdditionalTradeCost, static_cast<u32>(cost));
            break;
        }
        case M::kEnchantRandomly: {
            const bool book = item == gen::item::kBook, check = !book && f.flag;
            std::vector<u16> fit;
            const auto consider = [&](u16 e) {
                if (!check || loot::enchantment_supports(e, item)) fit.push_back(e);
            };
            if (f.any)
                reg::each(reg::registries[reg::enchantment::kRegistry], [&](u32 e) { consider(static_cast<u16>(e)); });
            else
                for (const u16 e : f.ids) consider(e);
            if (fit.empty()) break;  // Util.getRandomSafe: no draw
            const u32 e = one_of(fit);
            const i32 level = ctx.next_between(1, static_cast<i32>(loot::enchantment_max_level(e)));
            if (book) w.become(ItemStack(gen::item::kEnchantedBook, 1));
            if (!w.empty()) loot::enchant_stack(w.one, e, level);  // (updateEnchantments: "if (oldEnchantments == null) return")
            if (f.priced && ctx.priced)
                set_number(w.one, component::kAdditionalTradeCost,
                           static_cast<u32>((2 + ctx.next_int(5 + level * 10)) + 3 * level));
            break;
        }
        case M::kSetEnchantments:
            if (item == gen::item::kBook) w.one = transmuted(w.one, gen::item::kEnchantedBook);
            // updateEnchantments: "if (oldEnchantments == null) return ItemEnchantments.EMPTY" - and no level is asked for.
            if (nothing || item::effective(w.one, w.one.item() == gen::item::kEnchantedBook ? component::kStoredEnchantments
                                                                                            : component::kEnchantments)
                                   .state != State::kSet)
                break;
            for (const auto& [e, level] : f.each) loot::set_enchantment(w.one, e, int_of(level, ctx), f.flag);
            break;
        case M::kSetCustomData: {  // CustomData.update: what is left empty is no component
            nbt::Doc was, with;
            base::ByteBuf value;
            constexpr u8 kEmptyTag[] = {nbt::kCompound, nbt::kEnd};
            std::span<const u8> had = value_of(w, component::kCustomData);
            if (had.empty()) had = kEmptyTag;
            if (was.parse(had, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
                with.parse(f.bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone)
                break;
            put_u8(value, nbt::kCompound);
            nbt::merge(was.root(), with.root(), value);
            if (value.len > sizeof kEmptyTag)
                set_value(w.one, component::kCustomData, {value.data, value.len});
            else
                remove_component(w.one, component::kCustomData);
            break;
        }
        case M::kSetComponents: set_components(f, w); break;
        case M::kSmelt: {
            const item::Smelting made = item::smelting(w.one.item());
            const ItemStack result = item::cooked(made).with_count(1);
            if (result.empty()) break;
            const i64 n = static_cast<i64>(f.flag ? w.count : 1) * made.count;
            w.one = result;
            w.count = static_cast<i32>(std::min<i64>(n, result.max_stack()));
            break;
        }
        case M::kSetDamage: {
            if (nothing || !w.one.damageable()) break;
            const i32 most = item::max_damage(w.one);
            const float base = f.flag ? 1.0f - static_cast<float>(item::damage_value(w.one)) / static_cast<float>(most) : 0.0f;
            const float sum = float_of(f.number, ctx) + base;
            const float left = 1.0f - (sum < 0.0f ? 0.0f : std::min(sum, 1.0f));  // Mth.clamp
            const i32 damage = left == left ? static_cast<i32>(std::floor(left * static_cast<float>(most))) : 0;
            set_number(w.one, component::kDamage, static_cast<u32>(std::clamp(damage, 0, most)));
            break;
        }
        case M::kSetAttributes: set_attributes(f, w, ctx); break;
        case M::kSetName:
            if (!f.bytes.empty()) set_value(w.one, f.id, resolved(f, f.bytes, ctx));  // "this.name.ifPresent"
            break;
        case M::kExplorationMap:
            if (ctx.has_origin) {
                const i32 count = w.count;
                w.one = ctx.level.make_map(w.one, f.map, ctx.origin).with_count(1);
                w.count = count;
            }
            break;
        case M::kSetStewEffect: {
            if (item != gen::item::kSuspiciousStew || f.each.empty()) break;
            const auto& [effect, duration] = f.each[static_cast<usize>(ctx.next_int(static_cast<i32>(f.each.size())))];
            u32 ticks = static_cast<u32>(int_of(duration, ctx));
            if (!gen::effect::kInfo[effect].instantaneous) ticks *= 20;
            // SuspiciousStewEffects.withEffectAdded: the list - a count, then effect and duration each - and one more
            proto::Reader had(value_of(w, component::kSuspiciousStewEffects));
            const u32 n = had.remaining() ? had.varint() : 0;
            const std::span<const u8> rest = had.bytes(had.remaining());
            base::ByteBuf value;
            put_number(value, n + 1);
            put_bytes(value, rest);
            put_number(value, effect);
            put_number(value, ticks);
            set_value(w.one, component::kSuspiciousStewEffects, {value.data, value.len});
            break;
        }
        case M::kCopyName: {  // "if (maybeNameable instanceof Nameable nameable) itemStack.set(CUSTOM_NAME,
                              // nameable.getCustomName())"
            std::vector<u8> name;
            const u32 who = ctx.of(f.target);
            if (f.source == M::kOfBlock ? !ctx.has_entity || !ctx.level.block_name(ctx.block, name)
                                        : who == LootLevel::kNobody || !ctx.level.entity_name(who, name))
                break;
            if (name.empty())
                remove_component(w.one, component::kCustomName);
            else
                set_value(w.one, component::kCustomName, name);
            break;
        }
        case M::kSetContents: {
            std::vector<ItemStack> contents;
            items_of(f.entries, ctx, contents);
            if (!ctx.pay(cost::kElement * static_cast<i64>(contents.size()))) break;
            put_contents(w.one, f.id, contents);
            break;
        }
        case M::kModifyContents: {  // ContainerComponentManipulator.modifyItems
            std::vector<ItemStack> held;
            if (!stacks_within(w.one, f.id, held) || !ctx.pay(2 * cost::kElement * static_cast<i64>(held.size()))) break;
            for (ItemStack& s : held)
                if (!s.empty()) s = modified(f.terms[0], s, ctx);
            put_contents(w.one, f.id, held);
            break;
        }
        case M::kSetLootTable: set_value(w.one, component::kContainerLoot, f.bytes); break;
        case M::kSetLore: {
            proto::Reader had(value_of(w, component::kLore));
            Values now = f.list[0].values;
            for (std::vector<u8>& line : now) line = resolved(f, std::move(line), ctx);
            const Values lines = laid_over(f.list[0], had.remaining() ? take_list(had, &pass_text) : Values{}, now, kMostLines);
            base::ByteBuf value;
            put_list(value, lines);
            set_value(w.one, component::kLore, {value.data, value.len});
            break;
        }
        case M::kFillPlayerHead: {
            const u32 who = ctx.of(f.target);
            base::ByteBuf profile;
            if (item == gen::item::kPlayerHead && who != LootLevel::kNobody && ctx.level.profile(who, profile))
                set_value(w.one, component::kProfile, {profile.data, profile.len});
            break;
        }
        case M::kCopyCustomData: copy_data(f, w, ctx); break;
        case M::kCopyState:
            if (ctx.has_state) copy_state(f, w, ctx.state);
            break;
        case M::kSetBannerPattern: {
            base::ByteBuf value;
            proto::Reader had(value_of(w, component::kBannerPatterns)), more(f.bytes);
            const u32 before = f.flag && had.remaining() ? had.varint() : 0;
            put_number(value, before + more.varint());
            if (before) put_bytes(value, had.bytes(had.remaining()));
            put_bytes(value, more.bytes(more.remaining()));
            set_value(w.one, component::kBannerPatterns, {value.data, value.len});
            break;
        }
        case M::kSetPotion: set_potion(w, f.id); break;
        case M::kSetRandomPotion:
            if (f.any)
                set_potion(w, static_cast<u32>(ctx.next_int(static_cast<i32>(sreg::kPotionCount))));
            else if (!f.ids.empty())
                set_potion(w, one_of(f.ids));
            break;
        case M::kSetRandomDyes: {  // DyedItemColor.applyDyes: "itemStack.copyWithCount(1)"
            const i32 rolls = int_of(f.number, ctx);
            if (rolls <= 0) break;
            std::vector<u8> dyes;
            for (i32 i = 0; i < rolls && i < kMostRounds && ctx.pay(); ++i) dyes.push_back(static_cast<u8>(ctx.next_int(16)));
            w.become(nothing ? ItemStack() : item::with_dyes(w.one, dyes));  // ("copyWithCount(1)" of what is empty: EMPTY)
            break;
        }
        case M::kSetInstrument:  // InstrumentComponent, a Holder: the entry's id and one
            if (!f.ids.empty()) set_number(w.one, component::kInstrument, one_of(f.ids) + 1u);
            break;
        case M::kCopyComponents: copy_components(f, w, ctx); break;
        case M::kSetFireworks: {
            proto::Reader had(value_of(w, component::kFireworks));
            const u32 flight = had.remaining() ? had.varint() : 0;
            Values explosions = had.remaining() ? take_list(had, &pass_explosion) : Values{};
            if (f.list[0].there) explosions = laid_over(f.list[0], std::move(explosions), f.list[0].values, kMostExplosions);
            base::ByteBuf value;
            put_number(value, f.has[0] ? static_cast<u32>(f.generation) : flight);
            put_list(value, explosions);
            set_value(w.one, component::kFireworks, {value.data, value.len});
            break;
        }
        case M::kSetFireworkExplosion: {  // shape, colors, fade_colors, trail, twinkle: each said, or as it was
            proto::Reader had(value_of(w, component::kFireworkExplosion));
            const bool none = had.remaining() == 0;
            base::ByteBuf value;
            const u32 shape = none ? 0 : had.varint();
            put_number(value, f.has[0] ? static_cast<u32>(f.generation) : shape);
            for (usize i = 0; i < 2; ++i) {
                const u32 n = none ? 0 : had.varint();
                const std::span<const u8> was = none ? std::span<const u8>{} : had.bytes(n * 4);
                if (!f.has[1 + i]) {
                    put_number(value, n), put_bytes(value, was);
                    continue;
                }
                put_number(value, static_cast<u32>(f.colors[i].size()));
                for (const i32 c : f.colors[i]) value.commit(proto::put_be32(value.reserve(4), static_cast<u32>(c)));
            }
            const bool trail = !none && had.u8v() != 0, twinkle = !none && had.u8v() != 0;
            put_u8(value, f.has[3] ? f.trail : trail);
            put_u8(value, f.has[4] ? f.twinkle : twinkle);
            set_value(w.one, component::kFireworkExplosion, {value.data, value.len});
            break;
        }
        case M::kSetBookCover: {
            Written book(w);
            if (f.has[0]) book.title = f.bytes;
            if (f.has[1]) book.author = f.author;
            if (f.has[2]) book.generation = static_cast<u32>(f.generation);
            book.put(w.one);
            break;
        }
        case M::kSetWrittenBookPages: {
            Written book(w);
            book.pages = laid_over(f.list[0], std::move(book.pages), f.list[0].values, kAnyMany);
            book.resolved = false;  // withReplacedPages
            book.put(w.one);
            break;
        }
        case M::kSetWritableBookPages: {
            proto::Reader had(value_of(w, component::kWritableBookContent));
            const Values pages =
                laid_over(f.list[0], had.remaining() ? take_list(had, &pass_page) : Values{}, f.list[0].values, kMostPages);
            base::ByteBuf value;
            put_list(value, pages);
            set_value(w.one, component::kWritableBookContent, {value.data, value.len});
            break;
        }
        case M::kSetAmplifier:
            set_number(w.one, component::kOminousBottleAmplifier, static_cast<u32>(std::clamp(int_of(f.number, ctx), 0, 4)));
            break;
        case M::kToggleTooltips: {  // TooltipDisplay.withHidden
            proto::Reader had(value_of(w, component::kTooltipDisplay));
            const bool none = had.remaining() == 0;
            const u8 hide_all = none ? 0 : had.u8v();
            std::vector<u32> hidden(none ? 0 : had.varint());
            for (u32& type : hidden) type = had.varint();
            for (const auto& [type, shown] : f.shown) {
                const auto at = std::find(hidden.begin(), hidden.end(), type);
                if (shown && at != hidden.end()) hidden.erase(at);
                if (!shown && at == hidden.end()) hidden.push_back(type);
            }
            base::ByteBuf value;
            put_u8(value, hide_all);
            put_number(value, static_cast<u32>(hidden.size()));
            for (const u32 type : hidden) put_number(value, type);
            set_value(w.one, component::kTooltipDisplay, {value.data, value.len});
            break;
        }
        case M::kSetCustomModelData: set_model_data(f, w, ctx); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------- the functions, read

std::string not_here(std::string what) { return what + " is not read by this server yet"; }

// A value of a component as its codec reads what `build` writes - in the wire form -, for a part of it that a function has by
// itself.
template <class Build>
bool read_value(LootReading& r, u32 type, std::string_view what, std::vector<u8>& out, Build&& build) {
    base::ByteBuf tag, value;
    nbt::Writer w(tag);
    build(w);
    nbt::Doc doc;
    const item::Verdict v = doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone
                                ? item::Verdict::kMalformed
                                : item::value_from_nbt(type, doc.root(), value);
    if (v == item::Verdict::kUnsupported) return r.no(not_here("One of these " + std::string(what)));
    if (v != item::Verdict::kOk) return r.no("Not " + std::string(what));
    out.assign(value.data, value.data + value.len);
    return true;
}

// ComponentSerialization.CODEC
bool text_of(LootReading& r, nbt::Tag tag, std::vector<u8>& out) {
    base::ByteBuf text;
    const text::Result made = text::transcode(tag, text);
    if (made == text::Result::kUnsupported) return r.no(not_here("One of its text components"));
    if (made != text::Result::kOk) return r.no("Not a text component");
    out.assign(text.data, text.data + text.len);
    return true;
}
// LootContext.EntityTarget, of a text that is resolved for somebody.
bool read_resolver(LootReading& r, nbt::Tag in, ItemModifier& out) {
    const nbt::Tag tag = in.get("entity");
    out.for_target = static_cast<bool>(tag);
    return !tag || read_target(r, tag, out.target);
}
bool component_named(LootReading& r, nbt::Tag tag, u32& out) {
    const std::string name = loot_name(tag);
    out = item::find_component(name);
    return out != item::kNoComponent || r.no("Unknown component '" + name + "'");
}
bool read_holder(LootReading& r, nbt::Tag in, u32& out) {  // ContainerComponentManipulators.CODEC
    const nbt::Tag tag = in.get("component");
    if (!tag) return r.missing("component");
    return component_named(r, tag, out) && (holds_stacks(out) || r.no("No items in component"));
}
bool read_components(LootReading& r, nbt::Tag in, std::string_view key, std::vector<u16>& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag.collection()) return r.no("Not a list of components: " + std::string(key));
    for (const nbt::Tag t : tag.elements()) {
        u32 type;
        if (!component_named(r, t, type)) return false;
        out.push_back(static_cast<u16>(type));
    }
    return true;
}
void keep_tag(nbt::Tag tag, std::vector<u8>& out) {
    const std::span<const u8> payload = tag.bytes();
    out.reserve(payload.size() + 1);
    out.push_back(tag.type);
    out.insert(out.end(), payload.begin(), payload.end());
}

// LootContextArg: whose, by the name of a LootContext.EntityTarget, or "block_entity" or "tool".
bool read_source(LootReading& r, nbt::Tag tag, bool tool, ItemModifier& out) {
    const std::string name = tag.type == nbt::kString ? nbt::to_utf8(tag.str()) : std::string();
    out.source = name == "block_entity"   ? ItemModifier::kOfBlock
                 : tool && name == "tool" ? ItemModifier::kOfTool
                                          : ItemModifier::kOfEntity;
    return out.source != ItemModifier::kOfEntity || loot_target_named(name, out.target) || r.no("Unknown source '" + name + "'");
}

// ListOperation.codec(most)
bool read_listed(LootReading& r, nbt::Tag in, usize most, ItemModifier::Listed& out) {
    using L = ItemModifier::Listed;
    constexpr std::string_view kModes[] = {"replace_all", "replace_section", "insert", "append"};
    std::string mode;
    out.there = true;
    if (!read_string(r, in, "mode", mode)) return false;
    const auto* const at = std::find(std::begin(kModes), std::end(kModes), mode);
    if (at == std::end(kModes)) return r.no("Unknown mode of a list '" + mode + "'");
    out.mode = static_cast<L::Mode>(at - kModes);
    const auto count = [&](std::string_view key, i32& to) {  // ExtraCodecs.NON_NEGATIVE_INT.optionalFieldOf(key)
        const nbt::Tag tag = in.get(key);
        if (!tag) return true;
        if (!tag.numeric() || tag.as_int() < 0) return r.no("Value must be non-negative: " + std::string(key));
        to = tag.as_int();
        return true;
    };
    if ((out.mode == L::kReplaceSection || out.mode == L::kInsert) && !count("offset", out.offset)) return false;
    if (out.mode == L::kReplaceSection && !count("size", out.size)) return false;
    return out.size <= static_cast<i64>(most) ||
           r.no("Size value too large: " + std::to_string(out.size) + ", max size is " + std::to_string(most));
}

// The elements of a list that a component's codec reads as `key` of a compound - pages, explosions -, each by itself.
bool read_elements(LootReading& r, nbt::Tag list, u32 type, std::string_view key, std::string_view what, usize most,
                   void (*pass)(proto::Reader&), Values& out) {
    if (!list) return r.missing(key);
    if (!list.collection()) return r.no("Not a list: " + std::string(key));
    if (list.size() > most) return r.no("Too many " + std::string(what));
    std::vector<u8> value;
    const bool written = type == component::kWrittenBookContent;
    if (!read_value(r, type, what, value, [&](nbt::Writer& w) {
            w.root(nbt::kCompound);
            if (written) w.put_string("title", ""), w.put_string("author", "");
            w.put_raw(key, list.type, list.bytes());
            w.end_compound();
        }))
        return false;
    proto::Reader in(value);
    if (written) pass_page(in), in.str(kAnyLength);             // (its cover)
    if (written || type == component::kFireworks) in.varint();  // (its generation; how long it flies)
    out = take_list(in, pass);
    return in.ok || r.no("Not " + std::string(what));
}

// CustomModelData's four lists, each a ListOperation.StandAlone: {values, mode...}.
bool read_model_data(LootReading& r, nbt::Tag in, ItemModifier& out) {
    static constexpr std::string_view kLists[] = {"floats", "flags", "strings", "colors"};
    for (usize i = 0; i < 4; ++i) {
        const nbt::Tag tag = in.get(kLists[i]);
        if (!tag) continue;
        ItemModifier::Listed& to = out.list[i];
        const nbt::Tag values = tag.type == nbt::kCompound ? tag.get("values") : nbt::Tag{};
        if (!values.collection()) return r.missing("values");
        if (!read_listed(r, tag, kAnyMany, to)) return false;
        for (const nbt::Tag t : values.elements()) {
            if (i == 1) {
                if (!t.numeric()) return r.no("Not a boolean: flags");
                to.values.push_back({static_cast<u8>(t.as_bool())});
            } else if (i == 2) {
                if (t.type != nbt::kString) return r.no("Not a string: strings");
                base::ByteBuf b;
                put_text(b, nbt::to_utf8(t.str()));
                to.values.emplace_back(b.data, b.data + b.len);
            } else if (i == 3 && (t.collection() || (t.type == nbt::kString && t.str().starts_with('#')))) {
                // "Codec.withAlternative(ContextIntProviders.CODEC, ExtraCodecs.RGB_COLOR_CODEC, ContextIntProviders::exactly)"
                std::vector<u8> value;
                if (!read_value(r, component::kCustomModelData, "colours", value, [&](nbt::Writer& w) {
                        w.root(nbt::kCompound);
                        w.begin_list("colors", t.type, 1);
                        w.put_raw(t.bytes());
                        w.end_compound();
                    }))
                    return false;
                LootNumber& n = to.numbers.emplace_back();
                n.value =
                    value.size() >= 4
                        ? static_cast<i32>(__builtin_bswap32(*reinterpret_cast<const u32*>(value.data() + value.size() - 4)))
                        : 0;
            } else if (!read_number(r, t, i == 3, to.numbers.emplace_back())) {
                return false;
            }
        }
    }
    return true;
}

bool read_attributes(LootReading& r, nbt::Tag in, ItemModifier& out) {
    // AttributeModifier.Operation, EquipmentSlotGroup: by their ids
    static constexpr std::string_view kOperations[] = {"add_value", "add_multiplied_base", "add_multiplied_total"};
    static constexpr std::string_view kGroups[] = {"any",   "mainhand", "offhand", "hand", "feet",  "legs",
                                                   "chest", "head",     "armor",   "body", "saddle"};
    const auto word = [&](nbt::Tag tag, const auto& words, std::string_view what, u32& to) {
        const std::string_view name = tag.type == nbt::kString ? tag.str() : std::string_view();
        const auto* const at = std::find(std::begin(words), std::end(words), name);
        if (at == std::end(words)) return r.no("Unknown " + std::string(what) + " '" + nbt::to_utf8(name) + "'");
        to = static_cast<u32>(at - std::begin(words));
        return true;
    };
    const nbt::Tag modifiers = in.get("modifiers");
    if (!modifiers.collection()) return r.missing("modifiers");
    for (const nbt::Tag t : modifiers.elements()) {
        if (t.type != nbt::kCompound) return r.no("Not an attribute modifier");
        ItemModifier::Attribute& a = out.attributes.emplace_back();
        a.id = loot_name(t.get("id"));
        if (a.id.empty()) return r.missing("id");
        const nbt::Tag slots = t.get("slot");
        if (!t.get("operation") || !slots) return r.missing(slots ? "operation" : "slot");
        if (!read_entry(r, t, "attribute", "minecraft:attribute", a.attribute) ||
            !word(t.get("operation"), kOperations, "operation", a.operation) || !read_number(r, t, "amount", false, a.amount))
            return false;
        u32 slot;
        if (slots.collection()) {  // ExtraCodecs.compactListCodec: one of them, or a list
            for (const nbt::Tag s : slots.elements()) {
                if (!word(s, kGroups, "slot", slot)) return false;
                a.slots.push_back(static_cast<u8>(slot));
            }
        } else if (word(slots, kGroups, "slot", slot)) {
            a.slots.push_back(static_cast<u8>(slot));
        } else {
            return false;
        }
        if (a.slots.empty()) return r.no("List must have contents: slot");
    }
    return read_flag(r, in, "replace", true, out.flag);
}

bool read_map(LootReading& r, nbt::Tag in, ItemModifier& out) {
    const nbt::Tag to = in.get("destination"), zoom = in.get("zoom"), radius = in.get("search_radius");
    if (!to) return r.missing("destination");
    if ((zoom && !zoom.numeric()) || (radius && !radius.numeric())) return r.no("Not a number: zoom, search_radius");
    // (Any byte and any int in vanilla. A map of more than MapItemSavedData.MAX_SCALE is none this server draws or keeps, and one
    // search keeps all that wait behind it waiting: no further than `/locate` looks.)
    out.map.zoom = std::clamp<i32>(zoom ? static_cast<i8>(zoom.as_int()) : 2, 0, 4);
    out.map.radius = std::min(radius ? radius.as_int() : 50, worldgen::Search::kMaxRadius);
    const i32 mansion = registry_entry("minecraft:map_decoration_type", "minecraft:mansion");
    out.map.decoration = static_cast<u32>(std::max(mansion, 0));
    return read_entries(r, to, "minecraft:worldgen/structure", proto::Tags::Use::kWalked, out.map.structures) &&
           (!in.get("decoration") || read_entry(r, in, "decoration", "minecraft:map_decoration_type", out.map.decoration)) &&
           read_flag(r, in, "skip_existing_chunks", true, out.map.skip);
}

bool read_copies(LootReading& r, nbt::Tag in, ItemModifier& out) {
    // NbtProviders.CODEC: whose, or {type: "storage", source} and {type: "context", target}
    const nbt::Tag source = in.get("source"), ops = in.get("ops");
    if (!source || !ops.collection()) return r.missing(source ? "ops" : "source");
    if (source.type == nbt::kCompound) {
        const std::string type = loot_name(source.get("type"));
        if (type == "minecraft:storage") {
            out.source = ItemModifier::kOfStorage;
            out.name = loot_name(source.get("source"));
            if (out.name.empty()) return r.missing("source");
        } else if (type != "minecraft:context") {
            return r.no("Unknown type of data '" + type + "'");
        } else if (!read_source(r, source.get("target"), false, out)) {
            return false;
        }
    } else if (!read_source(r, source, false, out)) {
        return false;
    }
    for (const nbt::Tag t : ops.elements()) {
        if (t.type != nbt::kCompound) return r.no("Not an operation");
        ItemModifier::Copy& c = out.copies.emplace_back();
        std::string op;
        const auto path = [&](std::string_view key, nbt::Path& to) {
            std::string text;
            u32 cursor = 0;
            cmd::Error wrong;
            return read_string(r, t, key, text) &&
                   (cmd::parse_nbt_path(text, cursor, to, wrong) || r.no("Not a path of NBT: " + text));
        };
        if (!path("source", c.from) || !path("target", c.to) || !read_string(r, t, "op", op)) return false;
        if (op != "replace" && op != "append" && op != "merge") return r.no("Unknown operation '" + op + "'");
        c.op = op == "replace"  ? ItemModifier::Copy::kReplace
               : op == "append" ? ItemModifier::Copy::kAppend
                                : ItemModifier::Copy::kMerge;
    }
    return true;
}

bool read_functions(LootReading& r, nbt::Tag tag, ItemModifier& out);
// DataComponentPatch.CODEC, as far as whether it reads this.
bool components_readable(LootReading& r, nbt::Tag tag) {
    item::PatchId patch = 0;
    const item::Verdict v = item::patch_from_nbt(tag, patch);
    if (patch) item::patches().release(patch);
    if (v == item::Verdict::kUnsupported) return r.no(not_here("One of these components"));
    return v == item::Verdict::kOk || r.no("Not item components");
}

// The fields of the one it is, behind its `type`.
bool fields_of(LootReading& r, nbt::Tag in, std::string_view type, const std::string& name, ItemModifier& out) {
    using M = ItemModifier;
    const auto options = [&](std::string_view registry, bool optional) {
        const nbt::Tag tag = in.get("options");
        out.any = !tag;
        if (!tag) return optional || r.missing("options");
        return read_entries(r, tag, registry, proto::Tags::Use::kWalked, out.ids);
    };
    const auto number = [&](std::string_view key, bool whole) { return read_number(r, in, key, whole, out.number); };
    const auto flag = [&](std::string_view key, bool or_else) { return read_flag(r, in, key, or_else, out.flag); };
    const auto priced = [&] { return read_flag(r, in, "include_additional_cost_component", false, out.priced); };
    const auto modifier = [&](std::string_view key, bool optional) {
        const nbt::Tag tag = in.get(key);
        return tag ? read_item_modifier(r, tag, out.terms.emplace_back()) : optional || r.missing(key);
    };
    if (type == "sequence") {
        out.kind = M::kSequence;
        const nbt::Tag functions = in.get("functions");
        return functions ? read_functions(r, functions, out) : r.missing("functions");
    }
    if (type == "set_count") return out.kind = M::kSetCount, number("count", true) && flag("add", false);
    if (type == "set_item") {
        out.kind = M::kSetItem;
        return read_entry(r, in, "item", "minecraft:item", out.id) && (out.id != 0 || r.no("Item must not be minecraft:air"));
    }
    if (type == "enchant_with_levels")
        return out.kind = M::kEnchantWithLevels, number("levels", true) && options("minecraft:enchantment", true) && priced();
    if (type == "enchant_randomly")
        return out.kind = M::kEnchantRandomly,
               options("minecraft:enchantment", true) && flag("only_compatible", true) && priced();
    if (type == "set_enchantments") {
        out.kind = M::kSetEnchantments;
        if (!flag("add", false)) return false;
        const nbt::Tag map = in.get("enchantments");
        if (!map) return true;
        if (map.type != nbt::kCompound) return r.no("Not a map of enchantments");
        const nbt::ByName kept(map);
        for (const nbt::Tag t : map.entries()) {
            if (!kept.kept(t)) continue;
            std::string key = nbt::to_utf8(t.name());
            if (key.find(':') == std::string::npos) key.insert(0, "minecraft:");
            const i32 id = registry_entry("minecraft:enchantment", key);
            if (id < 0) return r.no("Unknown enchantment '" + key + "'");
            auto& [e, level] = out.each.emplace_back();
            e = static_cast<u16>(id);
            if (!read_number(r, t, true, level)) return false;
        }
        return true;
    }
    if (type == "set_custom_data") {
        out.kind = M::kSetCustomData;
        return in.get("tag") ? read_compound(r, in.get("tag"), out.bytes) : r.missing("tag");
    }
    if (type == "set_components") {
        out.kind = M::kSetComponents;
        const nbt::Tag tag = in.get("components");
        if (!tag) return r.missing("components");
        if (!components_readable(r, tag)) return false;
        return keep_tag(tag, out.bytes), true;
    }
    if (type == "furnace_smelt") return out.kind = M::kSmelt, flag("use_input_count", true);
    if (type == "enchanted_count_increase") {
        out.kind = M::kEnchantedCountIncrease;
        const nbt::Tag limit = in.get("limit");
        if (limit && !limit.numeric()) return r.no("Not a number: limit");
        if (limit) out.extra = limit.as_int();
        return read_entry(r, in, "enchantment", "minecraft:enchantment", out.id) && number("count", false);
    }
    if (type == "set_damage") return out.kind = M::kSetDamage, number("damage", false) && flag("add", false);
    if (type == "set_attributes") return out.kind = M::kSetAttributes, read_attributes(r, in, out);
    if (type == "set_name") {
        out.kind = M::kSetName;
        const nbt::Tag text = in.get("name");
        std::string to = "custom_name";
        if (in.get("target") && !read_string(r, in, "target", to)) return false;
        if (to != "custom_name" && to != "item_name") return r.no("Unknown target '" + to + "' of a name");
        out.id = to == "item_name" ? component::kItemName : component::kCustomName;
        return read_resolver(r, in, out) && (!text || text_of(r, text, out.bytes));
    }
    if (type == "exploration_map") return out.kind = M::kExplorationMap, read_map(r, in, out);
    if (type == "set_stew_effect") {
        out.kind = M::kSetStewEffect;
        const nbt::Tag effects = in.get("effects");
        if (!effects) return true;
        if (!effects.collection()) return r.no("Not a list of effects");
        for (const nbt::Tag t : effects.elements()) {
            u32 effect;
            if (t.type != nbt::kCompound) return r.no("Not an effect");
            if (!read_entry(r, t, "type", "minecraft:mob_effect", effect)) return false;
            for (const auto& [seen, duration] : out.each)
                if (seen == effect) return r.no("Encountered duplicate mob effect");
            auto& [id, duration] = out.each.emplace_back();
            id = static_cast<u16>(effect);
            if (!read_number(r, t, "duration", true, duration)) return false;
        }
        return true;
    }
    if (type == "copy_name")
        return out.kind = M::kCopyName, in.get("source") ? read_source(r, in.get("source"), false, out) : r.missing("source");
    if (type == "set_contents") {
        out.kind = M::kSetContents;
        const nbt::Tag entries = in.get("entries");
        if (!read_holder(r, in, out.id)) return false;
        if (!entries.collection()) return r.missing("entries");
        for (const nbt::Tag t : entries.elements())
            if (!read_loot_entry(r, t, out.entries.emplace_back())) return false;
        return true;
    }
    if (type == "modify_contents")
        return out.kind = M::kModifyContents, read_holder(r, in, out.id) && modifier("modifier", false);
    if (type == "filtered") {
        out.kind = M::kFiltered;
        const nbt::Tag filter = in.get("item_filter");
        out.has_pass = static_cast<bool>(in.get("on_pass"));
        return (filter ? read_item_filter(r, filter, out.filter) : r.missing("item_filter")) && modifier("on_pass", true) &&
               modifier("on_fail", true);
    }
    if (type == "limit_count") {
        out.kind = M::kLimitCount;
        const nbt::Tag limit = in.get("limit");
        if (!limit) return r.missing("limit");
        if (limit.type != nbt::kCompound) return r.no("Not a limit");
        const nbt::Tag least = limit.get("min"), most = limit.get("max");
        out.has_least = static_cast<bool>(least), out.has_most = static_cast<bool>(most);
        return (!least || read_number(r, least, true, out.bounds.emplace_back())) &&
               (!most || read_number(r, most, true, out.bounds.emplace_back()));
    }
    if (type == "apply_bonus") {
        out.kind = M::kApplyBonus;
        if (!in.get("formula")) return r.missing("formula");
        const std::string formula = loot_name(in.get("formula"));
        const std::string_view plain = plain_loot_name(formula);
        // ExtraCodecs.dispatchOptionalValue: what the formula takes is under `parameters`.
        const nbt::Tag parameters = in.get("parameters");
        const auto parameter = [&](std::string_view key, nbt::Tag& to) {
            to = parameters.type == nbt::kCompound ? parameters.get(key) : nbt::Tag{};
            return to.numeric() || r.missing(key);
        };
        nbt::Tag extra, probability;
        if (plain == "binomial_with_bonus_count") {
            if (!parameter("extra", extra) || !parameter("probability", probability)) return false;
            out.formula = M::kBinomialBonus, out.extra = extra.as_int(), out.probability = probability.as_float();
        } else if (plain == "uniform_bonus_count") {
            if (!parameter("bonusMultiplier", extra)) return false;
            out.formula = M::kUniformBonus, out.extra = extra.as_int();
        } else if (plain == "ore_drops") {
            out.formula = M::kOreDrops;
        } else {
            return r.no("Unknown formula '" + formula + "'");
        }
        return read_entry(r, in, "enchantment", "minecraft:enchantment", out.id);
    }
    if (type == "set_loot_table") {
        out.kind = M::kSetLootTable;
        const nbt::Tag table = in.get("loot_table_id"), seed = in.get("seed");
        if (!table) return r.missing("loot_table_id");
        if (seed && !seed.numeric()) return r.no("Not a number: seed");
        if (table.type != nbt::kString) return r.no("Only names of loot tables are supported");  // ID_ONLY_CODEC
        const std::string its = loot_name(table);
        if (its.empty() || (r.known && !loot_name_there(r.known, LootRegistry::kTable, its)))
            return r.no("Unknown loot table '" + its + "'");
        return read_value(r, component::kContainerLoot, "a loot table", out.bytes, [&](nbt::Writer& w) {
            w.root(nbt::kCompound);
            w.put_string("loot_table", its);
            w.put_long("seed", seed ? seed.as_long() : 0);
            w.end_compound();
        });
    }
    if (type == "explosion_decay") return out.kind = M::kExplosionDecay, true;
    if (type == "set_lore") {
        out.kind = M::kSetLore;
        const nbt::Tag lore = in.get("lore");
        if (!lore) return r.missing("lore");
        if (!lore.collection() || lore.size() > kMostLines) return r.no("Not a list of up to 256 texts");
        for (const nbt::Tag t : lore.elements())
            if (!text_of(r, t, out.list[0].values.emplace_back())) return false;
        return read_listed(r, in, kMostLines, out.list[0]) && read_resolver(r, in, out);
    }
    if (type == "fill_player_head")
        return out.kind = M::kFillPlayerHead,
               in.get("entity") ? read_target(r, in.get("entity"), out.target) : r.missing("entity");
    if (type == "copy_custom_data") return out.kind = M::kCopyCustomData, read_copies(r, in, out);
    if (type == "copy_state") {
        out.kind = M::kCopyState;
        const nbt::Tag properties = in.get("properties");
        if (!read_entry(r, in, "block", "minecraft:block", out.id)) return false;
        if (!properties.collection()) return r.missing("properties");
        for (const nbt::Tag t : properties.elements()) {
            if (t.type != nbt::kString) return r.no("Not a string: properties");
            out.names.push_back(nbt::to_utf8(t.str()));
        }
        // ("propertyNames.stream().map(definition::getProperty).filter(Objects::nonNull)")
        std::erase_if(out.names, [&](const std::string& n) {
            for (u32 i = 0, all = world::block_property_count(out.id); i < all; ++i)
                if (world::block_property(out.id, i).name == n) return false;
            return true;
        });
        return true;
    }
    if (type == "set_banner_pattern") {
        out.kind = M::kSetBannerPattern;
        const nbt::Tag patterns = in.get("patterns");
        if (!patterns || !in.get("append")) return r.missing(patterns ? "append" : "patterns");
        return flag("append", false) && read_value(r, component::kBannerPatterns, "patterns", out.bytes, [&](nbt::Writer& w) {
                   w.root(patterns.type);
                   w.put_raw(patterns.bytes());
               });
    }
    if (type == "set_potion") return out.kind = M::kSetPotion, read_entry(r, in, "id", "minecraft:potion", out.id);
    if (type == "set_random_potion") return out.kind = M::kSetRandomPotion, options("minecraft:potion", true);
    if (type == "set_random_dyes") {
        out.kind = M::kSetRandomDyes;
        if (!number("number_of_dyes", true)) return false;
        if (!out.number.bounded) return true;
        return out.number.most <= kMostRounds || r.no(not_here("A mixture of more than 65536 dyes"));
    }
    if (type == "set_instrument") return out.kind = M::kSetInstrument, options("minecraft:instrument", false);
    if (type == "copy_components") {
        out.kind = M::kCopyComponents;
        out.any = !in.get("include");
        return (in.get("source") ? read_source(r, in.get("source"), true, out) : r.missing("source")) &&
               (out.any || read_components(r, in, "include", out.ids)) &&
               (!in.get("exclude") || read_components(r, in, "exclude", out.without));
    }
    if (type == "set_fireworks") {
        out.kind = M::kSetFireworks;
        const nbt::Tag flight = in.get("flight_duration"), explosions = in.get("explosions");
        if (flight && !flight.numeric()) return r.no("Not a number: flight_duration");
        out.has[0] = static_cast<bool>(flight);
        if (flight) out.generation = static_cast<u8>(flight.as_int());  // ExtraCodecs.UNSIGNED_BYTE
        if (!explosions) return true;
        return read_listed(r, explosions, kMostExplosions, out.list[0]) &&
               read_elements(r, explosions.get("values"), component::kFireworks, "explosions", "firework explosions",
                             kMostExplosions, &pass_explosion, out.list[0].values);
    }
    if (type == "set_firework_explosion") {
        out.kind = M::kSetFireworkExplosion;
        static constexpr std::string_view kShapes[] = {"small_ball", "large_ball", "star", "creeper", "burst"};
        std::string shape;
        out.has[0] = static_cast<bool>(in.get("shape"));
        if (out.has[0]) {
            if (!read_string(r, in, "shape", shape)) return false;
            const auto* const at = std::find(std::begin(kShapes), std::end(kShapes), shape);
            if (at == std::end(kShapes)) return r.no("Unknown shape '" + shape + "'");
            out.generation = static_cast<i32>(at - kShapes);
        }
        for (usize i = 0; i < 2; ++i) {
            const nbt::Tag colors = in.get(i == 0 ? "colors" : "fade_colors");
            out.has[1 + i] = static_cast<bool>(colors);
            if (!colors) continue;
            if (!colors.collection()) return r.no("Not a list of colours");
            for (const nbt::Tag c : colors.elements()) {
                if (!c.numeric()) return r.no("Not a list of colours");
                out.colors[i].push_back(c.as_int());
            }
        }
        out.has[3] = static_cast<bool>(in.get("trail")), out.has[4] = static_cast<bool>(in.get("twinkle"));
        return read_flag(r, in, "trail", false, out.trail) && read_flag(r, in, "twinkle", false, out.twinkle);
    }
    if (type == "set_book_cover") {
        out.kind = M::kSetBookCover;
        const nbt::Tag title = in.get("title"), generation = in.get("generation");
        out.has[0] = static_cast<bool>(title), out.has[1] = static_cast<bool>(in.get("author"));
        out.has[2] = static_cast<bool>(generation);
        if (out.has[1] && !read_string(r, in, "author", out.author)) return false;
        if (generation) {
            if (!generation.numeric() || generation.as_int() < 0 || generation.as_int() > 3)
                return r.no("Value must be within range [0;3]: generation");
            out.generation = generation.as_int();
        }
        if (!title) return true;
        if (!read_value(r, component::kWrittenBookContent, "a title", out.bytes, [&](nbt::Writer& w) {
                w.root(nbt::kCompound);
                w.put_raw("title", title.type, title.bytes());
                w.put_string("author", "");
                w.end_compound();
            }))
            return false;
        proto::Reader its(out.bytes);
        pass_page(its);
        out.bytes.resize(out.bytes.size() - its.remaining());
        return true;
    }
    if (type == "set_written_book_pages" || type == "set_writable_book_pages") {
        const bool written = type == "set_written_book_pages";
        out.kind = written ? M::kSetWrittenBookPages : M::kSetWritableBookPages;
        return read_elements(r, in.get("pages"), written ? component::kWrittenBookContent : component::kWritableBookContent,
                             "pages", "pages", written ? kAnyMany : kMostPages, written ? &pass_written_page : &pass_page,
                             out.list[0].values) &&
               read_listed(r, in, written ? INT32_MAX : kMostPages, out.list[0]);
    }
    if (type == "toggle_tooltips") {
        out.kind = M::kToggleTooltips;
        const nbt::Tag toggles = in.get("toggles");
        if (toggles.type != nbt::kCompound) return r.missing("toggles");
        const nbt::ByName kept(toggles);
        for (const nbt::Tag t : toggles.entries()) {
            if (!kept.kept(t)) continue;
            const std::string key = nbt::to_utf8(t.name());
            const u32 id = item::find_component(key);
            if (id == item::kNoComponent) return r.no("Unknown component '" + key + "'");
            if (!t.numeric()) return r.no("Not a boolean: " + key);
            out.shown.emplace_back(static_cast<u16>(id), t.as_bool());
        }
        return true;
    }
    if (type == "set_ominous_bottle_amplifier") return out.kind = M::kSetAmplifier, number("amplifier", true);
    if (type == "set_custom_model_data") return out.kind = M::kSetCustomModelData, read_model_data(r, in, out);
    if (type == "discard") return out.kind = M::kDiscard, true;
    return r.no("Unknown type of item modifier '" + name + "'");
}

// What is written in one, by its bytes and by how many there are of what it goes through one by one.
i64 weight_of(const ItemModifier& f) {
    usize bytes = f.bytes.size() + f.author.size();
    usize each = f.each.size() + f.shown.size() + f.attributes.size() + f.copies.size() + f.names.size() + f.without.size() +
                 (f.ids.size() + f.colors[0].size() + f.colors[1].size()) / 8;
    for (const std::string& name : f.names) bytes += name.size();
    for (const ItemModifier::Listed& l : f.list) {
        each += l.values.size() + l.numbers.size();
        for (const std::vector<u8>& v : l.values) bytes += v.size();
    }
    i64 all = cost::of_bytes(bytes) + cost::kElement * static_cast<i64>(each);
    if (f.kind == ItemModifier::kSetComponents) {  // (each of them read as its codec does, whenever it is laid on a stack)
        nbt::Doc components;
        if (components.parse(f.bytes, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            all += cost::kDress * static_cast<i64>(components.root().size());
    }
    return all;
}

// LootItemFunctions.TYPED_CODEC: what a list of them holds - itself no list.
bool typed_modifier(LootReading& r, nbt::Tag tag, ItemModifier& out) {
    if (tag.type == nbt::kString) {
        out.kind = ItemModifier::kNamed;
        out.name = loot_name(tag);
        if (out.name.empty()) return r.no("Not an item modifier");
        return !r.known || named_modifier(r.known, out.name) || r.no("Unknown item modifier '" + out.name + "'");
    }
    if (tag.type != nbt::kCompound) return r.no("Not an item modifier");
    if (!tag.get("type")) return r.missing("type");
    const std::string name = loot_name(tag.get("type"));
    if (const nbt::Tag condition = tag.get("condition"))
        if (!read_condition(r, condition, out.condition.emplace_back())) return false;
    if (!fields_of(r, tag, plain_loot_name(name), name, out)) return false;
    out.weight = weight_of(out);
    return true;
}

bool read_functions(LootReading& r, nbt::Tag tag, ItemModifier& out) {  // LootItemFunctions.LIST_CODEC
    return each_of_set(r, tag, LootRegistry::kModifier,
                       [&](nbt::Tag t) { return typed_modifier(r, t, out.terms.emplace_back()); });
}

}  // namespace

// ---------------------------------------------------------------------------- the interface

bool read_item_modifier(LootReading& r, nbt::Tag tag, ItemModifier& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    if (!tag.collection() && !names_a_tag(tag)) return typed_modifier(r, tag, out);
    out.kind = ItemModifier::kSequence;  // SequenceFunction.INLINE_CODEC, which is the LIST_CODEC: a list, or a tag's name
    return read_functions(r, tag, out);
}
bool read_item_modifier(nbt::Tag tag, ItemModifier& out, std::string& why) {
    LootReading r{nullptr, why};
    return read_item_modifier(r, tag, out);
}
bool read_item_filter(nbt::Tag tag, ItemFilter& out, std::string& why) {
    LootReading r{nullptr, why};
    return read_item_filter(r, tag, out);
}

void apply_modifier(const ItemModifier& f, LootStack& w, LootContext& ctx) {
    if (f.condition.empty() || holds(f.condition[0], ctx)) run(f, w, ctx);
}

ItemStack modified(const ItemModifier& how, const ItemStack& stack, LootContext& ctx) {
    LootStack w(stack);
    apply_modifier(how, w, ctx);
    if (w.empty()) return {};
    return w.one.with_count(static_cast<u32>(std::min(w.count, static_cast<i32>(w.one.max_stack()))));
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
