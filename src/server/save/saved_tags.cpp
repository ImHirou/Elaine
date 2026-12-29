// SPDX-License-Identifier: GPL-3.0-or-later
// What the game holds, as the tags vanilla saves it as: BlockEntity.saveWithFullMetadata and
// Entity.saveWithoutId (26.3) - for `/data get`, and for whatever compares a tag with one
// (`@e[nbt=...]`) - and the way back: a block entity out of such a tag
// (BlockEntity.loadWithComponents), for `/setblock chest{...}`, for a block item that carries
// data, for a block entity of an imported world. Nothing here is what the server keeps on disk:
// that is server/save/persist.cpp, in a form of its own.
//
// Of a chest, a barrel and a furnace the server holds the stacks and the timers itself; what
// else their tag says - CustomName, lock, components, the recipes a furnace has used - is kept
// beside them as a tag (Chest::keep), each entry as its vanilla codec writes it, and read where
// it is acted on: the name when a menu opens, the lock before.
//
// Entries are written in the order vanilla's code puts them, because the text of `/data get`
// shows a compound in the order of a HashMap, and what that is depends on the order of arrival
// (nbt::map_order).
//
// Of an entity, what the server does not keep is written as the value vanilla gives a fresh one
// (Fire, Air, PortalCooldown...).
#include <bit>
#include <cstring>

#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "proto/identifier.hpp"
#include "server/locator.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/equipment.hpp"
#include "server/mobs/goals.hpp"
#include "server/records/scores.hpp"
#include "server/save/persist.hpp"
#include "server/save/tag_values.hpp"
#include "text/component.hpp"

#include PROTO_GEN_EFFECTS_HPP

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace gp = proto::gen::physics;

// BlockState.CODEC: a block's default state is its name; any other {id, properties} - the block by name and its
// properties by theirs (StateHolder.codec; not a chunk palette's {Name, Properties}).
void put_block_state(nbt::Writer& w, std::string_view name, world::BlockState state) {
    const u32 block = world::block_of(state);
    const world::BlockInfo& info = world::block_info(block);
    if (state == info.default_state) {
        w.put_string(name, world::block_name(block));
        return;
    }
    w.begin_compound(name);
    w.put_string("id", world::block_name(block));
    w.begin_compound("properties");
    // (The last property first: StateDefinition.appendPropertyCodec pairs what it has with the next - by name - and
    // a pair's second is put before its first. `/data get` shows a HashMap's order, which the order of arrival is part of.)
    for (u32 i = world::block_property_count(block); i-- > 0;) {
        const world::BlockProperty p = world::block_property(block, i);
        w.put_string(p.name, p.values[(state - info.first_state) / p.stride % p.values.size()]);
    }
    w.end_compound();
    w.end_compound();
}

// UUIDUtil.CODEC: four ints, the most significant first.
void put_uuid(nbt::Writer& w, std::string_view name, Uuid id) {
    const i32 parts[4] = {static_cast<i32>(id.hi >> 32), static_cast<i32>(id.hi), static_cast<i32>(id.lo >> 32),
                          static_cast<i32>(id.lo)};
    w.put_int_array(name, parts);
}
void put_uuids(nbt::Writer& w, std::string_view name, const std::vector<Uuid>& uuids) {
    w.begin_list(name, nbt::kIntArray, static_cast<u32>(uuids.size()));
    for (const Uuid& u : uuids) {
        w.put_int(4);
        for (const u64 half : {u.hi, u.lo}) w.put_int(static_cast<i32>(half >> 32)), w.put_int(static_cast<i32>(half));
    }
}

namespace {

// What the tag of a chest, a barrel or a furnace says: loadAdditional of BaseContainerBlockEntity,
// ChestBlockEntity / BarrelBlockEntity and AbstractFurnaceBlockEntity, and BlockEntity.components.
struct ContainerTag {
    ItemStack items[Chest::kSlots];
    i32 lit_remaining = 0, lit_total = 0, cook = 0, cook_total = 0;
    float speed = 1.0f;
    // Chest::num of the kinds that have numbers; of a jukebox, `resume`: the tag says how long its song has played.
    i32 num[Chest::kNumbers] = {};
    bool resume = false;
    i64 song_ticks = 0;
    // CustomName, lock, RecipesUsed, components - and LootTable with LootTableSeed, of a chest that is
    // still to be filled: a nameless compound; empty for none of them
    base::ByteBuf rest;
};

// Reads it as vanilla's ValueInput does: what is not there is its default, and of what is
// wrong vanilla keeps what the failed decode left it (DataResult's partial value) - a stack
// whose count is none is one of it, a lock one of whose fields is wrong is a lock without
// that field, an item that does not exist is no stack at all. False, and `why`, where the
// tag asks for something this server cannot do - a stack or a text it does not read: such a
// tag is not half taken.
// `components`: the entries of the block entity's components to keep when the tag is read
// without them (loadCustomOnly), else none - then the tag's own are read.
// `shelf`: a ShelfBlockEntity's tag - no BaseContainerBlockEntity, so no lock, no name and no loot table: its
// stacks, and whether they lie at its bottom. `pot`: a DecoratedPotBlockEntity's - none of those either, but a loot
// table; its one stack is `item`, and its sherds are kept.
// `kind`: the block's - a chiseled bookshelf, a jukebox and a campfire read numbers of their own, a jukebox its disc.
bool read_container_tag(nbt::Tag tag, u32 kind, u32 slots, bool furnace, bool shelf, bool pot, bool with_components,
                        nbt::Tag components, ContainerTag& out, std::string& why) {
    if (kind == gen::block_kind::kChiseledBookshelf) out.num[Chest::kLastSlot] = -1;  // DEFAULT_LAST_INTERACTED_SLOT
    if (tag.type != nbt::kCompound) return true;  // (nothing to read: everything is its default)
    nbt::Writer w(out.rest);
    bool any = false;
    const auto entry = [&](std::string_view name, std::span<const u8> nameless) {
        if (!any) w.root(nbt::kCompound);
        any = true;
        w.put_raw(name, static_cast<nbt::Type>(nameless[0]), nameless.subspan(1));
    };
    base::ByteBuf value;
    // ---- BaseContainerBlockEntity: lock (LockCode.fromTag), CustomName (parseCustomNameSafe)
    if (const nbt::Tag lock = tag.get("lock"); !shelf && !pot && lock.type == nbt::kCompound) {
        // A field of the predicate that is wrong is left out, and the rest is the lock: vanilla
        // goes on with what the failed decode left it (an optional field, absent).
        base::ByteBuf fields;
        nbt::Writer fw(fields);
        fw.root(nbt::kCompound);
        for (const std::string_view field : {"items", "count", "components", "predicates"}) {
            const nbt::Tag f = lock.get(field);
            if (!f) continue;
            base::ByteBuf one;
            nbt::Writer ow(one);
            ow.root(nbt::kCompound);
            ow.put_raw(field, f.type, f.bytes());
            ow.end_compound();
            nbt::Doc alone;
            alone.parse({one.data, one.len}, nbt::Form::kNameless, nbt::kTrusted);
            value.clear();
            const item::Verdict v = item::tag_component(item::component::kLock, alone.root(), value);
            if (v == item::Verdict::kUnsupported) {
                why = "Locks that test components";
                return false;
            }
            if (v == item::Verdict::kOk) fw.put_raw(field, f.type, f.bytes());
        }
        fw.end_compound();
        nbt::Doc kept;
        kept.parse({fields.data, fields.len}, nbt::Form::kNameless, nbt::kTrusted);
        value.clear();
        if (item::tag_component(item::component::kLock, kept.root(), value) == item::Verdict::kOk)
            entry("lock", {value.data, value.len});
    }
    if (const nbt::Tag name = tag.get("CustomName"); !shelf && !pot && name) {
        value.clear();
        const text::Result v = text::transcode(name, value);
        if (v == text::Result::kUnsupported) {
            why = "Names with parts of a text this server does not read";
            return false;
        }
        if (v == text::Result::kOk) entry("CustomName", {value.data, value.len});
    }
    // ---- the items: ContainerHelper.loadAllItems - unless a chest names a loot table to fill it from
    // (RandomizableContainer.tryLoadLootTable: the table's key and a seed, 0 if there is none; what
    // the tag says it holds is not read then).
    bool loot = false;
    if (!furnace && !shelf && kind != gen::block_kind::kBrewingStand) {  // (a brewing stand is filled from no table)
        const nbt::Tag table = tag.get("LootTable");
        proto::Identifier id;
        std::string name;
        if (table.type == nbt::kString && proto::parse_identifier(name = nbt::to_utf8(table.str()), id)) {
            loot = true;
            if (!any) w.root(nbt::kCompound);
            any = true;
            w.put_string("LootTable", std::string(id.ns) + ":" + std::string(id.path));
            if (const i64 seed = long_or(tag, "LootTableSeed", 0); seed != 0) w.put_long("LootTableSeed", seed);
        }
    }
    if (const nbt::Tag items = tag.get("Items"); !loot && items.type == nbt::kList) {
        for (const nbt::Tag e : items.elements()) {
            if (e.type != nbt::kCompound) continue;
            // ExtraCodecs.UNSIGNED_BYTE: a number's byte, unsigned; 0 if left out - or if it is no number.
            const nbt::Tag slot = e.get("Slot");
            const u32 at = slot.numeric() ? static_cast<u8>(slot.as_int()) : 0;
            ItemStack stack;
            const item::Verdict v = item::stack_from_nbt(e, stack, true);
            if (v == item::Verdict::kUnsupported) {
                why = "Items with components this server does not read";
                return false;
            }
            if (v == item::Verdict::kOk && at < slots) out.items[at] = std::move(stack);  // isValidInContainer
        }
    }
    // DecoratedPotBlockEntity.loadAdditional: `sherds`, a PotDecorations - one that is wrong is none - and, of a pot
    // without a loot table, `item`, a stack.
    if (const nbt::Tag sherds = tag.get("sherds"); pot && sherds) {
        value.clear();
        const item::Verdict v = item::value_from_nbt(item::component::kPotDecorations, sherds, value, true);
        if (v == item::Verdict::kUnsupported) {
            why = "sherds with components this server does not read";
            return false;
        }
        const bool none = value.len == 4 && !(value.data[0] | value.data[1] | value.data[2] | value.data[3]);
        if (v == item::Verdict::kOk && !none) {
            if (!any) w.root(nbt::kCompound);
            any = true;
            item::value_to_nbt(item::component::kPotDecorations, {value.data, value.len}, w, "sherds");
        }
    }
    if (const nbt::Tag held = tag.get("item"); pot && !loot && held.type == nbt::kCompound) {
        ItemStack stack;
        const item::Verdict v = item::stack_from_nbt(held, stack, true);
        if (v == item::Verdict::kUnsupported) {
            why = "an item with components this server does not read";
            return false;
        }
        if (v == item::Verdict::kOk) out.items[0] = std::move(stack);
    }
    // ChiseledBookShelfBlockEntity.loadAdditional: "input.getIntOr("last_interacted_slot", -1)".
    if (const nbt::Tag last = tag.get("last_interacted_slot"); kind == gen::block_kind::kChiseledBookshelf && last.numeric())
        out.num[Chest::kLastSlot] = last.int_value();
    // JukeboxBlockEntity.loadAdditional: `RecordItem`, a stack, and - where the tag says it - how long its song
    // has played.
    if (kind == gen::block_kind::kJukebox) {
        if (const nbt::Tag disc = tag.get("RecordItem"); disc.type == nbt::kCompound) {
            ItemStack stack;
            const item::Verdict v = item::stack_from_nbt(disc, stack, true);
            if (v == item::Verdict::kUnsupported) {
                why = "an item with components this server does not read";
                return false;
            }
            if (v == item::Verdict::kOk) out.items[0] = std::move(stack);
        }
        if (const nbt::Tag ticks = tag.get("ticks_since_song_started"); ticks.numeric())
            out.resume = true, out.song_ticks = ticks.long_value();
        // "input.getInt("playlist_position")": any int; none where the tag says none.
        const nbt::Tag at = tag.get("playlist_position");
        out.num[Chest::kHasPlaylist] = at.numeric();
        out.num[Chest::kPlaylist] = at.numeric() ? at.int_value() : -1;
    }
    // BrewingStandBlockEntity.loadAdditional: how far the brew is and how long it takes, the brews left in its fuel
    // and how many that fuel was good for, and its speed.
    if (kind == gen::block_kind::kBrewingStand) {
        out.num[Chest::kBrewTime] = int_or(tag, "BrewTime", 0);
        out.num[Chest::kBrewTotal] = int_or(tag, "total_brew_time", 400);
        out.num[Chest::kBrewFuel] = int_or(tag, "Fuel", 0);
        out.num[Chest::kBrewFuelTotal] = int_or(tag, "total_fuel", 20);
        out.num[Chest::kBrewSpeed] = static_cast<i32>(std::bit_cast<u32>(float_or(tag, "speed_multiplier", 1.0f)));
        // ("if (this.brewTime > 0) this.ingredient = this.items.get(3).getItem()")
        if (out.num[Chest::kBrewTime] > 0) out.num[Chest::kBrewReagent] = static_cast<i32>(out.items[3].item());
    }
    // LecternBlockEntity.loadAdditional: `Book`, a stack, and the page it is open at.
    if (kind == gen::block_kind::kLectern) {
        if (const nbt::Tag book = tag.get("Book"); book.type == nbt::kCompound) {
            ItemStack stack;
            const item::Verdict v = item::stack_from_nbt(book, stack, true);
            if (v == item::Verdict::kUnsupported) {
                why = "an item with components this server does not read";
                return false;
            }
            if (v == item::Verdict::kOk) out.items[0] = std::move(stack);
        }
        if (const nbt::Tag page = tag.get("Page"); page.numeric()) out.num[Chest::kPage] = page.int_value();
    }
    // CampfireBlockEntity.loadAdditional: `CookingTimes` and `CookingTotalTimes`, int arrays - as many of each as
    // there are, four at most; none where the tag has no such array.
    if (kind == gen::block_kind::kCampfire) {
        const auto ints = [&](std::string_view name, i32* to) {
            const nbt::Tag array = tag.get(name);
            if (array.type != nbt::kIntArray) return;
            u32 i = 0;
            for (const nbt::Tag v : array.elements()) {
                if (i >= 4) break;
                to[i++] = v.as_int();
            }
        };
        ints("CookingTimes", out.num + Chest::kCookProgress);
        ints("CookingTotalTimes", out.num + Chest::kCookTotal);
    }
    // ShelfBlockEntity.loadAdditional: "input.getBooleanOr("align_items_to_bottom", false)" - kept where it is true.
    if (shelf && bool_or(tag, "align_items_to_bottom", false)) {
        if (!any) w.root(nbt::kCompound);
        any = true;
        w.put_byte("align_items_to_bottom", 1);
    }
    if (furnace) {
        out.cook = int_or(tag, "cooking_time_spent", 0);
        out.cook_total = int_or(tag, "cooking_total_time", 0);
        out.lit_remaining = int_or(tag, "lit_time_remaining", 0);
        out.lit_total = int_or(tag, "lit_total_time", 0);
        out.speed = float_or(tag, "speed_multiplier", out.speed);
        // RecipesUsed: recipes and how often - the experience it owes. Nothing here reads it.
        if (const nbt::Tag used = tag.get("RecipesUsed"); used.type == nbt::kCompound && used.size()) {
            bool ok = true;
            for (const nbt::Tag e : used.entries()) {
                proto::Identifier id;
                const std::string key = nbt::to_utf8(e.name());
                ok &= e.numeric() && proto::parse_identifier(key, id);
            }
            if (ok) {
                if (!any) w.root(nbt::kCompound);
                any = true;
                w.put_raw("RecipesUsed", nbt::kCompound, used.bytes());
            }
        }
    }
    // ---- BlockEntity.components: DataComponentMap.CODEC - component and value; what is wrong is left out
    if (!with_components) {
        if (components.type == nbt::kCompound && components.size()) {
            if (!any) w.root(nbt::kCompound);
            any = true;
            w.put_raw("components", nbt::kCompound, components.bytes());
        }
    } else if (const nbt::Tag given = tag.get("components"); given.type == nbt::kCompound) {
        base::ByteBuf map;
        nbt::Writer mw(map);
        mw.root(nbt::kCompound);
        u32 n = 0;
        const nbt::ByName names(given);
        for (const nbt::Tag e : given.entries()) {
            if (!names.kept(e)) continue;
            const std::string key = nbt::to_utf8(e.name());
            const u32 type = item::find_component(key);
            if (type == item::kNoComponent || item::transient(type)) continue;
            value.clear();
            const item::Verdict v = item::value_from_nbt(type, e, value, true);
            if (v == item::Verdict::kUnsupported) {
                why = "Block entities with components this server does not read";
                return false;
            }
            if (v != item::Verdict::kOk) continue;
            item::value_to_nbt(type, {value.data, value.len}, mw, item::component_name(type));
            ++n;
        }
        mw.end_compound();
        if (n) entry("components", {map.data, map.len});
    }
    if (any) w.end_compound();
    return true;
}

// The components of a block entity's tag (DataComponentMap.CODEC), as a tag to keep: {components: {...}},
// empty for none. False: one of them is a component this server does not read.
bool read_components(nbt::Tag given, base::ByteBuf& rest) {
    if (given.type != nbt::kCompound) return true;
    base::ByteBuf map, value;
    nbt::Writer mw(map);
    mw.root(nbt::kCompound);
    u32 n = 0;
    const nbt::ByName names(given);
    for (const nbt::Tag e : given.entries()) {
        if (!names.kept(e)) continue;
        const std::string key = nbt::to_utf8(e.name());
        const u32 type = item::find_component(key);
        if (type == item::kNoComponent || item::transient(type)) continue;
        value.clear();
        const item::Verdict v = item::value_from_nbt(type, e, value, true);
        if (v == item::Verdict::kUnsupported) return false;
        if (v != item::Verdict::kOk) continue;
        item::value_to_nbt(type, {value.data, value.len}, mw, item::component_name(type));
        ++n;
    }
    mw.end_compound();
    if (!n) return true;
    nbt::Writer w(rest);
    w.root(nbt::kCompound);
    w.put_raw("components", nbt::kCompound, {map.data + 1, map.len - 1});
    w.end_compound();
    return true;
}

// SkullBlockEntity / BannerBlockEntity.loadAdditional, as a tag to keep: what the class reads of `tag` - each
// entry by the codec of the item component it is (decor_entries), written as vanilla would write it back,
// and one that is wrong left out as vanilla leaves it out - and after them its components: those of `tag`
// (`with_components`), else `components` as they are. Nothing in `keep` for a tag that says none of it. False:
// an entry, or a component, this server does not read.
bool read_decor_tag(bool banner, nbt::Tag tag, bool with_components, nbt::Tag components, base::ByteBuf& keep) {
    base::ByteBuf out, value, rest;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    u32 n = 0;
    for (const DecorEntry& e : decor_entries(banner)) {
        const nbt::Tag t = tag.get(e.name);
        if (!t) continue;
        value.clear();
        const item::Verdict v = item::value_from_nbt(e.component, t, value, true);
        if (v == item::Verdict::kUnsupported) return false;
        // ("if (!patterns.equals(BannerPatternLayers.EMPTY))": a banner of no patterns saves none)
        if (v != item::Verdict::kOk || (e.component == item::component::kBannerPatterns && value.len == 1 && value.data[0] == 0))
            continue;
        item::value_to_nbt(e.component, {value.data, value.len}, w, e.name);
        ++n;
    }
    nbt::Doc doc;
    if (with_components) {
        if (!read_components(tag.get("components"), rest)) return false;
        components = rest.len && doc.parse({rest.data, rest.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone
                         ? doc.root().get("components")
                         : nbt::Tag{};
    }
    if (components.type == nbt::kCompound) {
        w.put_raw("components", components.type, components.bytes());
        ++n;
    }
    w.end_compound();
    if (n) keep.append(out.data, out.len);
    return true;
}

// BrushableBlockEntity.loadAdditional, as a tag to keep: the table it is drawn from and its seed (tryLoadLootTable) -
// or, with none, the stack it holds - and after them its components, as read_decor_tag has them. False: a stack,
// or a component, this server does not read. (`hit_direction` is a side nothing saves: the first stroke's.)
bool read_brushable_tag(nbt::Tag tag, bool with_components, nbt::Tag components, base::ByteBuf& keep) {
    base::ByteBuf out, rest;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    u32 n = 0;
    if (const nbt::Tag table = tag.get("LootTable"); table.type == nbt::kString) {
        w.put_raw("LootTable", table.type, table.bytes());
        if (const i64 seed = long_or(tag, "LootTableSeed", 0); seed != 0) w.put_long("LootTableSeed", seed);
        ++n;
    } else if (const nbt::Tag held = tag.get("item"); held.type == nbt::kCompound) {
        ItemStack stack;
        const item::Verdict v = item::stack_from_nbt(held, stack, true);
        if (v == item::Verdict::kUnsupported) return false;
        if (v == item::Verdict::kOk && !stack.empty()) {
            w.begin_compound("item");
            item::stack_to_nbt(stack, w);
            w.end_compound();
            ++n;
        }
    }
    nbt::Doc doc;
    if (with_components) {
        if (!read_components(tag.get("components"), rest)) return false;
        components = rest.len && doc.parse({rest.data, rest.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone
                         ? doc.root().get("components")
                         : nbt::Tag{};
    }
    if (components.type == nbt::kCompound) {
        w.put_raw("components", components.type, components.bytes());
        ++n;
    }
    w.end_compound();
    if (n) keep.append(out.data, out.len);
    return true;
}

// SignBlockEntity.loadAdditional: allow_op_features, front_text, back_text, is_waxed. A text
// that is wrong is an empty one (SignText.EMPTY); one this server does not read is refused. One that may run commands loses its
// filtered lines with it (resolveLines: "data.asMutable()" - in a level or not).
struct SignTag {
    base::ByteBuf text[2];
    bool waxed = false, allow_op = false;
};
bool read_sign_tag(nbt::Tag tag, SignTag& out, std::string& why) {
    out.allow_op = bool_or(tag, "allow_op_features", false);
    out.waxed = bool_or(tag, "is_waxed", false);
    for (u32 side = 0; side < 2; ++side) {
        const nbt::Tag text = tag.get(side == 0 ? "front_text" : "back_text");
        if (!text) continue;
        const item::Verdict v = item::value_from_nbt(item::component::kSignTextFront, text, out.text[side]);
        if (v == item::Verdict::kUnsupported) {
            why = "Signs with parts of a text this server does not read";
            return false;
        }
        if (v != item::Verdict::kOk) out.text[side].clear();
        if (out.allow_op) drop_filtered_lines(out.text[side]);
    }
    return true;
}

// HopperBlockEntity / CrafterBlockEntity.loadAdditional, what they read beyond a container's: a hopper's cooldown;
// of a crafter how long it still shows that it made something, the empty slots that are shut, and whether a signal
// holds it.
void machine_from_tag(Chest& c, nbt::Tag tag) {
    if (tag.type != nbt::kCompound) return;
    if (c.hopper) c.timer = int_or(tag, "TransferCooldown", -1);
    if (!c.crafter) return;
    c.crafting = int_or(tag, "crafting_ticks_remaining", 0);
    c.disabled = 0;
    if (const nbt::Tag shut = tag.get("disabled_slots"); shut.type == nbt::kIntArray)
        for (const nbt::Tag v : shut.elements())
            if (const i32 slot = v.as_int(); slot > -1 && slot < 9 && c.items[slot].empty())
                c.disabled |= static_cast<u16>(1u << slot);
    c.triggered = int_or(tag, "triggered", 0) == 1;
}

}  // namespace

// ---------------------------------------------------------------------------- block entities

// BeaconBlockEntity.loadAdditional, into what a beacon keeps: its effects - by name, of those a beacon gives
// ("filter(VALID_EFFECTS::contains)") - then its name and its lock (parseCustomNameSafe, LockCode.fromTag) and its
// components, as a container's are read. False where the tag holds what this server does not read.
bool Game::read_beacon_tag(nbt::Tag tag, bool with_components, nbt::Tag components, base::ByteBuf& keep, std::string& why) {
    ContainerTag read;
    if (!read_container_tag(tag, gen::block_kind::kBeacon, 0, true, false, false, with_components, components, read, why))
        return false;
    nbt::Writer w(keep);
    w.root(nbt::kCompound);
    u32 entries = 0;
    for (const std::string_view name : {"primary_effect", "secondary_effect"}) {
        const nbt::Tag e = tag.get(name);
        const u32 effect = e.type == nbt::kString ? find_effect(e.str()) : gen::effect::kCount;
        if (effect >= gen::effect::kCount || !beacon_gives(effect)) continue;
        w.put_string(name, gen::effect::kInfo[effect].name);
        ++entries;
    }
    nbt::Doc rest;
    if (read.rest.len && rest.parse({read.rest.data, read.rest.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
        for (const nbt::Tag e : rest.root().entries()) {
            if (e.name() != "CustomName" && e.name() != "lock" && e.name() != "components") continue;
            w.put_raw(e.name(), e.type, e.bytes());
            ++entries;
        }
    w.end_compound();
    if (!entries) keep.clear();
    return true;
}

// EnchantingTableBlockEntity.loadAdditional: its name (parseCustomNameSafe) - and no lock, which it has none of.
bool Game::read_enchanting_tag(nbt::Tag tag, bool with_components, nbt::Tag components, base::ByteBuf& keep, std::string& why) {
    ContainerTag read;
    if (!read_container_tag(tag, gen::block_kind::kEnchantingTable, 0, true, false, false, with_components, components, read,
                            why))
        return false;
    nbt::Writer w(keep);
    w.root(nbt::kCompound);
    u32 entries = 0;
    nbt::Doc rest;
    if (read.rest.len && rest.parse({read.rest.data, read.rest.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
        for (const nbt::Tag e : rest.root().entries()) {
            if (e.name() != "CustomName" && e.name() != "components") continue;
            w.put_raw(e.name(), e.type, e.bytes());
            ++entries;
        }
    w.end_compound();
    if (!entries) keep.clear();
    return true;
}

nbt::Tag Game::kept_entry(u32 keep, std::string_view name, nbt::Doc& doc) const {
    if (keep == kNone || doc.parse(opaque_[keep], nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return {};
    return doc.root().get(name);
}

bool Game::can_load_block_entity(u32 block, nbt::Tag tag, std::string& why) {
    const u32 kind = world::block_info(block).kind;
    if (sign_kind(kind)) {
        SignTag read;
        base::ByteBuf rest;
        if (!read_sign_tag(tag, read, why)) return false;
        if (!read_components(tag.get("components"), rest)) why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (decor_kind(kind)) {
        base::ByteBuf keep;
        if (!read_decor_tag(banner_kind(kind), tag, true, {}, keep))
            why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (kind == gen::block_kind::kBrushable) {
        base::ByteBuf keep;
        if (!read_brushable_tag(tag, true, {}, keep)) why = "Block entities with stacks or components this server does not read";
        return why.empty();
    }
    if (kind == gen::block_kind::kBeacon) {
        base::ByteBuf keep;
        return read_beacon_tag(tag, true, {}, keep, why);
    }
    if (kind == gen::block_kind::kEnchantingTable) {
        base::ByteBuf keep;
        return read_enchanting_tag(tag, true, {}, keep, why);
    }
    if (kind == gen::block_kind::kSpawner || kind == gen::block_kind::kTrialSpawner) {
        // (BaseSpawner.load: what does not read is left as it was; TrialSpawner.load: ...is its default)
        base::ByteBuf rest;
        if (!read_components(tag.get("components"), rest)) why = "Block entities with components this server does not read";
        return why.empty();
    }
    // (TheEndGatewayBlockEntity.loadAdditional, CreakingHeartBlockEntity's: what does not read is its default, or nobody)
    if (kind == gen::block_kind::kEndGateway || kind == gen::block_kind::kCreakingHeart) {
        base::ByteBuf rest;
        if (!read_components(tag.get("components"), rest)) why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (kind == gen::block_kind::kBeehive) {  // (its bees as leniently as vanilla reads them: a list that does not read is none)
        base::ByteBuf rest;
        if (!read_components(tag.get("components"), rest)) why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (kind == gen::block_kind::kVault) {  // (a stack of its this server does not read: refused)
        Vault v;
        base::ByteBuf rest;
        if (!read_vault(tag, v))
            why = "Vaults with stacks this server does not read";
        else if (!read_components(tag.get("components"), rest))
            why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (kind == gen::block_kind::kCommandBlock) {  // (its name and its last output: texts this server reads)
        CommandBlockState read;
        base::ByteBuf rest;
        if (!read_command_block_tag(tag, read, why)) return false;
        if (!read_components(tag.get("components"), rest)) why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (game_master_kind(kind)) {  // (what its loadAdditional takes - a text of a test instance's this server reads)
        base::ByteBuf rest, entries;
        nbt::Writer w(entries);
        w.root(nbt::kCompound);
        if (!read_game_master(kind, tag, static_cast<world::BlockState>(world::block_info(block).first_state), {}, w))
            why = "Block entities with texts this server does not read";
        else if (!read_components(tag.get("components"), rest))
            why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (kind == gen::block_kind::kConduit || gadget_kind(kind)) {  // (a Target or none; an OutputSignal or none)
        base::ByteBuf rest;
        if (!read_components(tag.get("components"), rest)) why = "Block entities with components this server does not read";
        return why.empty();
    }
    if (!chest_kind(kind) && kind != gen::block_kind::kFurnace)
        return true;  // no block entity of this server's: nothing is loaded
    ContainerTag read;
    const bool shelf = bare_container(kind), pot = kind == gen::block_kind::kDecoratedPot;
    return read_container_tag(tag, kind, chest_kind(kind) ? container_size(kind) : Furnace::kSlots, !chest_kind(kind), shelf, pot,
                              true, {}, read, why);
}

Game::Loaded Game::load_block_entity(BlockPos pos, nbt::Tag tag, bool with_components, bool& changed, std::string& why) {
    changed = false;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref) return Loaded::kNone;
    if (ref->data & kOpaqueBlockEntity) {
        why = "Block entities that were imported as they are";
        return Loaded::kRefused;
    }
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    if (sign_kind(kind)) {
        SignTag read;
        base::ByteBuf rest, before, after;
        if (!read_sign_tag(tag, read, why)) return Loaded::kRefused;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        if (read.allow_op)  // resolveLines - in a level: a sign that comes with its chunk is in none yet, and stays as it is
            for (base::ByteBuf& side : read.text) Scores::resolve_sign(*this, side, pos);
        save_block_entity(pos.x, pos.y, pos.z, before);
        Sign& sign = signs_[ref->data];
        for (u32 side = 0; side < 2; ++side)
            sign.text[side].assign(read.text[side].data, read.text[side].data + read.text[side].len);
        sign.waxed = read.waxed, sign.allow_op = read.allow_op;
        if (with_components) {
            drop_kept(sign.keep);
            sign.keep = keep_tag({rest.data, rest.len});
        }
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) sign_changed(ref->data);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kConduit) {  // ConduitBlockEntity.loadAdditional: whom it hunts
        base::ByteBuf rest, before, after;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        Conduit& c = conduits_[ref->data];
        c.hunting = uuid_of(tag.get("Target"), c.target);  // EntityReference.read(input, "Target")
        if (with_components) {
            drop_kept(c.keep);
            c.keep = keep_tag({rest.data, rest.len});
        }
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) {
            show_conduit(ref->data);
            world_.block_changed(pos.x, pos.y, pos.z);
            world_.mark_dirty(pos.x, pos.z);
        }
        return Loaded::kOk;
    }
    if (decor_kind(kind)) {  // SkullBlockEntity / BannerBlockEntity.loadAdditional
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf keep, before, after;
        nbt::Doc old;
        if (!read_decor_tag(banner_kind(kind), tag, with_components, kept_entry(g.keep, "components", old), keep)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        drop_kept(g.keep);
        g.keep = keep_tag({keep.data, keep.len});
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) decor_changed(pos);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kVault) {  // VaultBlockEntity.loadAdditional (server/blocks/vaults.cpp)
        Gadget& g = gadgets_[ref->data];
        Vault* v = vault_of(ref->data);
        base::ByteBuf rest, before, after;
        if (!v) return Loaded::kNone;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        Vault read = *v;
        if (!read_vault(tag, read)) {
            why = "Vaults with stacks this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        read.total_ejections = v->total_ejections;  // (VaultServerData.set leaves it)
        *v = std::move(read);
        if (with_components) {  // (its components: those of the tag)
            nbt::Doc doc;
            drop_kept(g.keep);
            g.keep = keep_tag({rest.data, rest.len});
            (void)doc;
        }
        v->parsed = true;
        store_vault(*vault_of(ref->data));
        show_vault(pos);
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kSpawner || kind == gen::block_kind::kTrialSpawner) {
        // SpawnerBlockEntity.loadAdditional (server/blocks/spawners.cpp), TrialSpawnerBlockEntity's (trial_config.cpp)
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf rest, before, after;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        if (with_components) {
            drop_kept(g.keep);
            if (rest.len) g.keep = keep_tag({rest.data, rest.len});
        }
        if (SpawnerState* s = kind == gen::block_kind::kSpawner ? spawner_of(ref->data) : nullptr)
            read_spawner_tag(tag, *s, pos, true);
        if (TrialSpawner* s = kind == gen::block_kind::kTrialSpawner ? trial_spawner_of(ref->data) : nullptr) {
            read_trial_spawner(tag, *s);
            show_trial_spawner(pos);
            world_.block_changed(pos.x, pos.y, pos.z);  // "if (this.level != null) this.markUpdated()"
        }
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kEndGateway) {  // TheEndGatewayBlockEntity.loadAdditional (server/blocks/portal_blocks.cpp)
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf rest, before, after;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        if (Gateway* gw = gateway_of(ref->data)) read_gateway_tag(tag, *gw);
        if (with_components) {
            drop_kept(g.keep);
            if (rest.len) g.keep = keep_tag({rest.data, rest.len});
        }
        show_gateway(pos);
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kCreakingHeart) {  // CreakingHeartBlockEntity.loadAdditional (server/blocks/creaking_hearts.cpp)
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf rest, before, after;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        if (CreakingHeart* h = heart_of(ref->data)) read_heart_tag(tag, *h);
        if (with_components) {
            drop_kept(g.keep);
            if (rest.len) g.keep = keep_tag({rest.data, rest.len});
        }
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        heart_changed(pos);  // (setCreakingInfo and clearCreakingInfo each say so, whatever was there)
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kBeehive) {  // BeehiveBlockEntity.loadAdditional (server/blocks/hives.cpp)
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf rest, before, after;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        if (Hive* h = hive_of(ref->data)) read_hive_tag(tag, *h);
        if (with_components) {
            drop_kept(g.keep);
            if (rest.len) g.keep = keep_tag({rest.data, rest.len});
        }
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kBeacon || kind == gen::block_kind::kEnchantingTable) {  // BeaconBlockEntity.loadAdditional
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf keep, before, after;
        nbt::Doc old;
        const nbt::Tag components = with_components ? nbt::Tag{} : kept_entry(g.keep, "components", old);
        if (kind == gen::block_kind::kBeacon ? !read_beacon_tag(tag, with_components, components, keep, why)
                                             : !read_enchanting_tag(tag, with_components, components, keep, why))
            return Loaded::kRefused;
        save_block_entity(pos.x, pos.y, pos.z, before);
        drop_kept(g.keep);
        g.keep = keep_tag({keep.data, keep.len});
        if (kind == gen::block_kind::kBeacon) show_beacon(pos);  // (an enchanting table shows nothing: no update tag)
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kCommandBlock) {  // CommandBlockEntity.loadAdditional (server/blocks/command_blocks.cpp)
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf rest, before, after;
        CommandBlockState read;
        if (!read_command_block_tag(tag, read, why)) return Loaded::kRefused;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        load_command_block(pos, tag, true);  // (in the world: one that becomes automatic is ticked)
        if (with_components) {
            drop_kept(g.keep);
            if (rest.len) g.keep = keep_tag({rest.data, rest.len});
        }
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    if (game_master_kind(kind)) {  // loadAdditional of the four (server/blocks/game_master.cpp)
        base::ByteBuf rest, keep, before, after, old_bytes;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        const world::BlockState state = world_.block(pos.x, pos.y, pos.z);
        nbt::Doc old;
        const nbt::Tag old_entries = game_master_entries(pos, old_bytes, old);
        nbt::Writer w(keep);
        w.root(nbt::kCompound);
        if (!read_game_master(kind, tag, state, old_entries, w)) {
            why = "Block entities with texts this server does not read";
            return Loaded::kRefused;
        }
        Gadget& g = gadgets_[ref->data];
        nbt::Doc components_doc;
        const nbt::Tag components =
            with_components
                ? (components_doc.parse({rest.data, rest.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone
                       ? components_doc.root().get("components")
                       : nbt::Tag{})
                : kept_entry(g.keep, "components", components_doc);
        if (components) w.put_raw("components", nbt::kCompound, components.bytes());
        w.end_compound();
        save_block_entity(pos.x, pos.y, pos.z, before);
        drop_kept(g.keep);
        g.keep = keep_tag({keep.data, keep.len});
        // TestBlockEntity.loadAdditional: "powered = input.getBooleanOr("powered", false)"
        if (kind == gen::block_kind::kTestBlock) g.value = (g.value & ~1) | (bool_or(tag, "powered", false) ? 1 : 0);
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        // StructureBlockEntity.loadAdditional ends with updateBlockState: its block takes its mode (UPDATE_CLIENTS).
        if (kind == gen::block_kind::kStructureBlock) {
            nbt::Doc now;
            base::ByteBuf now_bytes;
            const std::string_view mode = game_master_entries(pos, now_bytes, now).get("mode").str();
            constexpr std::string_view kModes[4] = {"SAVE", "LOAD", "CORNER", "DATA"};
            for (u32 m = 0; m < 4; ++m)
                if (mode == kModes[m] && state != world::block_info_of(state).first_state + m)
                    set_block(pos, static_cast<world::BlockState>(world::block_info_of(state).first_state + m), kUpdateClients);
        }
        if (changed) decor_changed(pos);
        return Loaded::kOk;
    }
    if (kind == gen::block_kind::kBrushable) {  // BrushableBlockEntity.loadAdditional
        Gadget& g = gadgets_[ref->data];
        base::ByteBuf keep, before, after;
        nbt::Doc old;
        if (!read_brushable_tag(tag, with_components, kept_entry(g.keep, "components", old), keep)) {
            why = "Block entities with stacks or components this server does not read";
            return Loaded::kRefused;
        }
        save_block_entity(pos.x, pos.y, pos.z, before);
        drop_kept(g.keep);
        g.keep = keep_tag({keep.data, keep.len});
        save_block_entity(pos.x, pos.y, pos.z, after);
        changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
        if (changed) decor_changed(pos);
        return Loaded::kOk;
    }
    if (gadget_kind(kind)) {  // ComparatorBlockEntity.loadAdditional: "input.getIntOr("OutputSignal", 0)"
        base::ByteBuf rest;
        if (with_components && !read_components(tag.get("components"), rest)) {
            why = "Block entities with components this server does not read";
            return Loaded::kRefused;
        }
        if (kind == gen::block_kind::kSculkCatalyst) {  // SculkCatalystBlockEntity.loadAdditional: the spreader's cursors
            base::ByteBuf was, now;
            save_block_entity(pos.x, pos.y, pos.z, was);
            load_sculk_cursors(ref->data, tag.get("cursors"));
            if (with_components) {
                drop_kept(gadgets_[ref->data].keep);
                gadgets_[ref->data].keep = keep_tag({rest.data, rest.len});
            }
            save_block_entity(pos.x, pos.y, pos.z, now);
            changed = was.len != now.len || std::memcmp(was.data, now.data, was.len) != 0;
            if (changed) world_.mark_dirty(pos.x, pos.z);
            return Loaded::kOk;
        }
        if (ear_kind(kind)) {  // SculkSensorBlockEntity / SculkShriekerBlockEntity.loadAdditional (server/vibrations.cpp)
            base::ByteBuf was, now;
            save_block_entity(pos.x, pos.y, pos.z, was);
            if (Ear* ear = ear_of(ref->data)) read_ear_tag(tag, kind == gen::block_kind::kSculkShrieker, *ear);
            if (with_components) {
                drop_kept(gadgets_[ref->data].keep);
                gadgets_[ref->data].keep = keep_tag({rest.data, rest.len});
            }
            save_block_entity(pos.x, pos.y, pos.z, now);
            changed = was.len != now.len || std::memcmp(was.data, now.data, was.len) != 0;
            if (changed) world_.mark_dirty(pos.x, pos.z);
            return Loaded::kOk;
        }
        Gadget& g = gadgets_[ref->data];
        const i32 before = g.value;
        if (kind == gen::block_kind::kComparator) g.value = int_or(tag, "OutputSignal", 0);
        // PotentSulfurBlockEntity.loadAdditional: "input.getInt("countdown").ifPresent(...)"
        if (const nbt::Tag countdown = tag.get("countdown"); kind == gen::block_kind::kPotentSulfur && countdown.numeric())
            g.value = countdown.int_value();
        if (with_components) {
            drop_kept(g.keep);
            g.keep = keep_tag({rest.data, rest.len});
        }
        changed = before != g.value;
        if (changed) world_.mark_dirty(pos.x, pos.z);
        return Loaded::kOk;
    }
    const bool chest = chest_kind(kind);
    if (!chest && kind != gen::block_kind::kFurnace) return Loaded::kNone;
    const auto keep = [&, id = ref->data]() -> u32& { return chest ? chests_[id].keep : furnaces_[id].keep; };
    nbt::Doc kept;
    ContainerTag read;
    const bool shelf = bare_container(kind), pot = kind == gen::block_kind::kDecoratedPot;
    if (!read_container_tag(tag, kind, chest ? container_size(kind) : Furnace::kSlots, !chest, shelf, pot, with_components,
                            with_components ? nbt::Tag{} : kept_entry(keep(), "components", kept), read, why))
        return Loaded::kRefused;
    base::ByteBuf before, after;
    save_block_entity(pos.x, pos.y, pos.z, before);
    // (JukeboxBlockEntity.loadAdditional: a song that played to another disc stops. Ahead of whatever is held here of it: a list
    // goes on then, for which the chest over it may have to be made - and all of those move.)
    const u32 id = ref->data;
    if (kind == gen::block_kind::kJukebox && !chests_[id].items[0].empty() &&
        !item::same_item_same_components(read.items[0], chests_[id].items[0]))
        jukebox_stop(id);
    if (chest) {
        Chest& c = chests_[id];
        for (u32 i = 0; i < Chest::kSlots; ++i) c.items[i] = std::move(read.items[i]);
        machine_from_tag(c, tag);
        if (kind == gen::block_kind::kChiseledBookshelf || kind == gen::block_kind::kCampfire)
            for (u32 n = 0; n < Chest::kNumbers; ++n) c.num[n] = read.num[n];
        if (kind == gen::block_kind::kBrewingStand) {  // (which bottles its block shows is the block entity's own to know)
            const i32 bottles = c.num[Chest::kBrewBottles];
            for (u32 n = 0; n < Chest::kNumbers; ++n) c.num[n] = read.num[n];
            c.num[Chest::kBrewBottles] = bottles;
        }
        if (kind == gen::block_kind::kLectern) {
            const cmd::Source as = Scores::source_at(*this, pos, "Lectern");
            lectern_set_book(id, c.items[0].take(), read.num[Chest::kPage], &as);
        }
        if (kind == gen::block_kind::kJukebox) {
            // (Behind that stop, which may have gone on to the next disc of a list - which is lost then, as vanilla's is.)
            for (const u32 n : {Chest::kPlaylist, Chest::kHasPlaylist}) chests_[id].num[n] = read.num[n];
            if (read.resume) jukebox_resume(id, read.song_ticks);
        }
    } else {
        Furnace& f = furnaces_[id];
        for (u32 i = 0; i < Furnace::kSlots; ++i) f.items[i] = std::move(read.items[i]);
        f.cook = read.cook, f.cook_total = read.cook_total, f.lit_remaining = read.lit_remaining, f.lit_total = read.lit_total;
        f.speed = read.speed;
    }
    drop_kept(keep());
    keep() = keep_tag({read.rest.data, read.rest.len});
    save_block_entity(pos.x, pos.y, pos.z, after);
    changed = before.len != after.len || std::memcmp(before.data, after.data, before.len) != 0;
    if (changed) world_.mark_dirty(pos.x, pos.z);
    if (changed && shelf) container_changed(pos);  // (what it holds is seen: ShelfBlockEntity.setChanged)
    // (what a command made of it is shown: its update tag, sendBlockUpdated)
    if (changed && (pot || kind == gen::block_kind::kCampfire)) {
        container_changed(pos);
        world_.block_changed(pos.x, pos.y, pos.z);
    }
    return Loaded::kOk;
}

bool Game::adopt_kept_block_entity(BlockPos pos, world::BlockState state, u32 type, std::span<const u8> tag) {
    const world::BlockInfo& info = world::block_info_of(state);
    const bool chest = chest_kind(info.kind);
    const bool conduit = info.kind == gen::block_kind::kConduit;
    const bool gadget = gadget_kind(info.kind);
    if ((!chest && info.kind != gen::block_kind::kFurnace && !sign_kind(info.kind) && !conduit && !gadget) ||
        type != info.block_entity)
        return false;
    nbt::Doc doc;
    if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
    if (decor_kind(info.kind)) {  // a head or a banner of a vanilla world - or of a structure - is whose, and what, it was
        base::ByteBuf keep;
        if (!read_decor_tag(banner_kind(info.kind), doc.root(), true, {}, keep)) return false;
        const u32 data = new_gadget(pos);
        gadgets_[data].keep = keep_tag({keep.data, keep.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kBrushable) {  // suspicious sand of a structure names its table
        base::ByteBuf keep;
        if (!read_brushable_tag(doc.root(), true, {}, keep)) return false;
        const u32 data = new_gadget(pos);
        gadgets_[data].keep = keep_tag({keep.data, keep.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kVault) {  // a vault of a trial chamber: its table, its key, whom it rewarded
        Vault v;
        base::ByteBuf rest;
        if (!read_vault(doc.root(), v) || !read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        gadgets_[data].keep = keep_tag(tag);  // (what it is is read from it: show_vault)
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kSpawner || info.kind == gen::block_kind::kTrialSpawner) {
        // a spawner of a dungeon, of a vanilla world: what it makes, how often; one of a trial chamber: its configs
        base::ByteBuf rest;
        if (!read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        if (SpawnerState* s = info.kind == gen::block_kind::kSpawner ? spawner_of(data) : nullptr)
            read_spawner_tag(doc.root(), *s, pos, false);
        if (TrialSpawner* s = info.kind == gen::block_kind::kTrialSpawner ? trial_spawner_of(data) : nullptr)
            read_trial_spawner(doc.root(), *s);
        if (rest.len) gadgets_[data].keep = keep_tag({rest.data, rest.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kEndGateway) {  // a gateway of the end, of a vanilla world: its age and its exit
        base::ByteBuf rest;
        if (!read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        if (Gateway* g = gateway_of(data)) read_gateway_tag(doc.root(), *g);
        if (rest.len) gadgets_[data].keep = keep_tag({rest.data, rest.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_gateway(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kCreakingHeart) {  // a heart of a pale oak, of a vanilla world: whose creaking it is
        base::ByteBuf rest;
        if (!read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        if (CreakingHeart* h = heart_of(data)) read_heart_tag(doc.root(), *h);
        if (rest.len) gadgets_[data].keep = keep_tag({rest.data, rest.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_heart(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kBeehive) {  // a nest of a tree, of a vanilla world: its bees in it
        base::ByteBuf rest;
        if (!read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        if (Hive* h = hive_of(data)) read_hive_tag(doc.root(), *h);
        if (rest.len) gadgets_[data].keep = keep_tag({rest.data, rest.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kBeacon || info.kind == gen::block_kind::kEnchantingTable) {
        // a beacon of a vanilla world gives what it gave; an enchanting table is named as it was
        base::ByteBuf keep;
        std::string why;
        if (info.kind == gen::block_kind::kBeacon ? !read_beacon_tag(doc.root(), true, {}, keep, why)
                                                  : !read_enchanting_tag(doc.root(), true, {}, keep, why))
            return false;
        const u32 data = new_gadget(pos);
        gadgets_[data].keep = keep_tag({keep.data, keep.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (info.kind == gen::block_kind::kCommandBlock) {  // a command block of a vanilla world: what it had, nothing scheduled
        base::ByteBuf rest;
        CommandBlockState read;
        std::string why;
        if (!read_command_block_tag(doc.root(), read, why) || !read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        load_command_block(pos, doc.root(), false);
        if (rest.len) gadgets_[data].keep = keep_tag({rest.data, rest.len});
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (game_master_kind(info.kind)) {  // a structure block, a jigsaw of a vanilla world - or of a structure's template
        base::ByteBuf rest, keep;
        nbt::Writer w(keep);
        w.root(nbt::kCompound);
        if (!read_components(doc.root().get("components"), rest) || !read_game_master(info.kind, doc.root(), state, {}, w))
            return false;
        nbt::Doc components_doc;
        if (components_doc.parse({rest.data, rest.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            if (const nbt::Tag components = components_doc.root().get("components"))
                w.put_raw("components", nbt::kCompound, components.bytes());
        w.end_compound();
        const u32 data = new_gadget(pos);
        gadgets_[data].keep = keep_tag({keep.data, keep.len});
        if (info.kind == gen::block_kind::kTestBlock) gadgets_[data].value = bool_or(doc.root(), "powered", false) ? 1 : 0;
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (gadget) {  // a comparator of a vanilla world gives what it gave
        base::ByteBuf rest;
        if (!read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_gadget(pos);
        if (info.kind == gen::block_kind::kComparator) gadgets_[data].value = int_or(doc.root(), "OutputSignal", 0);
        if (const nbt::Tag countdown = doc.root().get("countdown");
            info.kind == gen::block_kind::kPotentSulfur && countdown.numeric())
            gadgets_[data].value = countdown.int_value();
        gadgets_[data].keep = keep_tag({rest.data, rest.len});
        if (info.kind == gen::block_kind::kSculkCatalyst) load_sculk_cursors(data, doc.root().get("cursors"));
        if (Ear* ear = ear_kind(info.kind) ? ear_of(data) : nullptr)  // one of an ancient city, of a vanilla world
            read_ear_tag(doc.root(), info.kind == gen::block_kind::kSculkShrieker, *ear);
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        if (shown_gadget(info.kind)) show_decor(pos);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (conduit) {  // a conduit of a vanilla world hunts whom it hunted
        base::ByteBuf rest;
        if (!read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_conduit(pos);
        conduits_[data].hunting = uuid_of(doc.root().get("Target"), conduits_[data].target);
        conduits_[data].keep = keep_tag({rest.data, rest.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        if (conduits_[data].hunting) show_conduit(data);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    if (sign_kind(info.kind)) {  // a sign of a vanilla world shows what is written on it
        SignTag read;
        base::ByteBuf rest;
        std::string why;
        if (!read_sign_tag(doc.root(), read, why) || !read_components(doc.root().get("components"), rest)) return false;
        const u32 data = new_sign(pos);
        for (u32 side = 0; side < 2; ++side)
            signs_[data].text[side].assign(read.text[side].data, read.text[side].data + read.text[side].len);
        signs_[data].waxed = read.waxed, signs_[data].allow_op = read.allow_op;
        signs_[data].keep = keep_tag({rest.data, rest.len});
        world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
        show_sign(data);
        world_.mark_dirty(pos.x, pos.z);
        return true;
    }
    ContainerTag read;
    std::string why;
    const bool shelf = bare_container(info.kind), pot = info.kind == gen::block_kind::kDecoratedPot;
    if (!read_container_tag(doc.root(), info.kind, chest ? container_size(info.kind) : Furnace::kSlots, !chest, shelf, pot, true,
                            {}, read, why))
        return false;
    u32 data;
    if (chest) {
        data = new_chest(pos);
        for (u32 i = 0; i < Chest::kSlots; ++i) chests_[data].items[i] = std::move(read.items[i]);
        chests_[data].keep = keep_tag({read.rest.data, read.rest.len});
        machine_from_tag(chests_[data], doc.root());
        if (info.kind == gen::block_kind::kChiseledBookshelf || info.kind == gen::block_kind::kCampfire ||
            info.kind == gen::block_kind::kBrewingStand)
            for (u32 n = 0; n < Chest::kNumbers; ++n) chests_[data].num[n] = read.num[n];
        if (info.kind == gen::block_kind::kLectern) lectern_set_book(data, chests_[data].items[0].take(), read.num[Chest::kPage]);
        if (info.kind == gen::block_kind::kJukebox) {
            for (const u32 n : {Chest::kPlaylist, Chest::kHasPlaylist}) chests_[data].num[n] = read.num[n];
            if (read.resume) jukebox_resume(data, read.song_ticks);
        }
    } else {
        data = new_furnace(pos, cooker_of(type));
        Furnace& f = furnaces_[data];
        for (u32 i = 0; i < Furnace::kSlots; ++i) f.items[i] = std::move(read.items[i]);
        f.cook = read.cook, f.cook_total = read.cook_total, f.lit_remaining = read.lit_remaining, f.lit_total = read.lit_total;
        f.speed = read.speed;
        f.keep = keep_tag({read.rest.data, read.rest.len});
    }
    world_.add_block_entity(pos.x, pos.y, pos.z, type, data);
    if (info.kind == gen::block_kind::kShelf) show_shelf(pos);
    if (info.kind == gen::block_kind::kCampfire) show_items(pos);
    if (pot) show_pot(pos);
    world_.mark_dirty(pos.x, pos.z);  // (it is written as a chest from now on)
    return true;
}

// PistonMovingBlockEntity.saveAdditional: what it moves, which way its piston points (Direction.LEGACY_ID_CODEC:
// the direction's number), how far it had come at its last tick, and the two flags.
void Game::write_moving_piston(const MovingPiston& m, nbt::Writer& w) {
    put_block_state(w, "blockState", m.moved);
    w.put_int("facing", m.direction);
    w.put_float("progress", m.progress_o);
    w.put_byte("extending", m.extending ? 1 : 0);
    w.put_byte("source", m.source ? 1 : 0);
}

// What a client is shown of a block on its way (BlockEntity.getUpdateTag: saveCustomOnly) - as it is made. A client
// that is near moves it by itself, from the piston's block event; one that is sent the chunk later begins here.
void Game::show_moving_piston(u32 data) {
    const MovingPiston& m = moving_[data];
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_moving_piston(m, w);
    w.end_compound();
    world_.set_block_entity_tag(m.x, m.y, m.z, {tag.data, tag.len});
}

Game::Saved Game::save_block_entity(i32 x, i32 y, i32 z, base::ByteBuf& out) {
    const world::BlockEntityRef* ref = world_.block_entity(x, y, z);
    if (!ref) return Saved::kNone;
    if (ref->data & kOpaqueBlockEntity) {  // kept as the tag vanilla saved: that is the tag
        const std::vector<u8>& kept = opaque_[ref->data & ~kOpaqueBlockEntity];
        // One that generation only knew to be there has none: what it would save as is what its
        // class makes of a new one, and no class of it is here.
        if (kept.empty()) return Saved::kUnknown;
        out.append(kept.data(), kept.size());
        return Saved::kOk;
    }
    const u32 kind = world::block_info_of(world_.block(x, y, z)).kind;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (sign_kind(kind)) {  // SignBlockEntity.saveAdditional, BlockEntity.components, saveMetadata
        const Sign& sign = signs_[ref->data];
        write_sign_tag(sign, w);
        nbt::Doc doc;
        if (const nbt::Tag components = kept_entry(sign.keep, "components", doc)) {
            w.put_raw("components", components.type, components.bytes());
        } else {
            w.begin_compound("components");
            w.end_compound();
        }
        w.put_string("id", world::block_entity_type_name(ref->type));
        w.put_int("x", x);
        w.put_int("y", y);
        w.put_int("z", z);
        w.end_compound();
        return Saved::kOk;
    }
    if (kind == gen::block_kind::kMovingPiston) {  // PistonMovingBlockEntity.saveAdditional, BlockEntity.components, saveMetadata
        write_moving_piston(moving_[ref->data], w);
        w.begin_compound("components");
        w.end_compound();
        w.put_string("id", world::block_entity_type_name(ref->type));
        w.put_int("x", x);
        w.put_int("y", y);
        w.put_int("z", z);
        w.end_compound();
        return Saved::kOk;
    }
    if (gadget_kind(kind)) {  // ComparatorBlockEntity.saveAdditional (a daylight detector saves nothing of its own)
        const Gadget& g = gadgets_[ref->data];
        if (kind == gen::block_kind::kComparator) w.put_int("OutputSignal", g.value);
        if (kind == gen::block_kind::kPotentSulfur) w.put_int("countdown", g.value);  // PotentSulfurBlockEntity.saveAdditional
        if (game_master_kind(kind)) write_game_master(kind, g, world_.block(x, y, z), w);  // server/blocks/game_master.cpp
        if (kind == gen::block_kind::kBeacon) write_beacon(ref->data, w);                  // server/blocks/beacons.cpp
        if (kind == gen::block_kind::kCommandBlock)  // CommandBlockEntity.saveAdditional (server/blocks/command_blocks.cpp)
            if (const CommandBlockState* c = command_block_of(ref->data)) write_command_block(*c, w);
        if (kind == gen::block_kind::kBeehive)  // BeehiveBlockEntity.saveAdditional (server/blocks/hives.cpp)
            if (const Hive* h = hive_of(ref->data)) write_hive(*h, w);
        if (kind == gen::block_kind::kSpawner)  // SpawnerBlockEntity.saveAdditional (server/blocks/spawners.cpp)
            if (const SpawnerState* s = spawner_of(ref->data)) write_spawner(*s, w, false);
        if (kind == gen::block_kind::kTrialSpawner)  // TrialSpawnerBlockEntity.saveAdditional (server/blocks/trial_config.cpp)
            if (const TrialSpawner* s = trial_spawner_of(ref->data)) write_trial_spawner(*s, w);
        if (kind == gen::block_kind::kEndGateway)  // TheEndGatewayBlockEntity.saveAdditional (server/blocks/portal_blocks.cpp)
            if (const Gateway* gw = gateway_of(ref->data)) write_gateway(*gw, w);
        if (kind == gen::block_kind::kCreakingHeart)  // CreakingHeartBlockEntity.saveAdditional
            if (const CreakingHeart* h = heart_of(ref->data)) write_heart(*h, w);
        if (kind == gen::block_kind::kEnchantingTable) {  // EnchantingTableBlockEntity's
            nbt::Doc kept;
            if (const nbt::Tag name = kept_entry(g.keep, "CustomName", kept)) w.put_raw("CustomName", name.type, name.bytes());
        }
        if (const Vault* v = kind == gen::block_kind::kVault ? vault_of(ref->data) : nullptr) write_vault(*v, w, false);
        if (kind == gen::block_kind::kSculkCatalyst) save_sculk_cursors(g, w);  // SculkCatalystBlockEntity.saveAdditional
        if (const Ear* ear = ear_kind(kind) ? ear_of(ref->data) : nullptr)      // SculkSensor-, SculkShriekerBlockEntity's
            write_ear(*ear, kind == gen::block_kind::kSculkShrieker, w);
        if (decor_kind(kind)) write_decor_entries(kind, g.keep, w);  // SkullBlockEntity / BannerBlockEntity.saveAdditional
        nbt::Doc doc;
        if (kind == gen::block_kind::kBrushable) {  // BrushableBlockEntity.saveAdditional: its table, or else its stack
            nbt::Doc kept;
            if (const nbt::Tag table = kept_entry(g.keep, "LootTable", kept)) {
                w.put_raw("LootTable", table.type, table.bytes());
                if (const nbt::Tag seed = kept.root().get("LootTableSeed")) w.put_raw("LootTableSeed", seed.type, seed.bytes());
            } else if (const nbt::Tag held = kept_entry(g.keep, "item", kept)) {
                w.put_raw("item", held.type, held.bytes());
            }
        }
        if (const nbt::Tag components = kept_entry(g.keep, "components", doc)) {
            w.put_raw("components", components.type, components.bytes());
        } else {
            w.begin_compound("components");
            w.end_compound();
        }
        w.put_string("id", world::block_entity_type_name(ref->type));
        w.put_int("x", x);
        w.put_int("y", y);
        w.put_int("z", z);
        w.end_compound();
        return Saved::kOk;
    }
    if (kind == gen::block_kind::kConduit) {  // ConduitBlockEntity.saveAdditional, BlockEntity.components, saveMetadata
        const Conduit& c = conduits_[ref->data];
        if (c.hunting) put_uuid(w, "Target", c.target);
        nbt::Doc doc;
        if (const nbt::Tag components = kept_entry(c.keep, "components", doc)) {
            w.put_raw("components", components.type, components.bytes());
        } else {
            w.begin_compound("components");
            w.end_compound();
        }
        w.put_string("id", world::block_entity_type_name(ref->type));
        w.put_int("x", x);
        w.put_int("y", y);
        w.put_int("z", z);
        w.end_compound();
        return Saved::kOk;
    }
    // ContainerHelper.saveAllItems: the slots that hold something.
    const auto items = [&](const ItemStack* stacks, u32 n) {
        u32 held = 0;
        for (u32 i = 0; i < n; ++i) held += !stacks[i].empty();
        w.begin_list("Items", held ? nbt::kCompound : nbt::kEnd, held);
        for (u32 i = 0; i < n; ++i) {
            if (stacks[i].empty()) continue;
            w.put_byte("Slot", static_cast<i8>(i));
            item::stack_to_nbt(stacks[i], w);
            w.end_compound();
        }
    };
    // What is kept beside it, each entry where vanilla's code puts it.
    const u32 keep = chest_kind(kind) ? chests_[ref->data].keep : furnaces_[ref->data].keep;
    nbt::Doc kept_doc;
    nbt::Tag kept{};
    if (keep != kNone && kept_doc.parse(opaque_[keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
        kept = kept_doc.root();
    const auto kept_as_is = [&](std::string_view name) {
        const nbt::Tag e = kept.get(name);
        if (e) w.put_raw(name, e.type, e.bytes());
        return static_cast<bool>(e);
    };
    if (kind ==
        gen::block_kind::kShelf) {  // ShelfBlockEntity.saveAdditional: its stacks - a list, of none too - and how they lie
        items(chests_[ref->data].items, kShelfSlots);
        w.put_byte("align_items_to_bottom", kept.get("align_items_to_bottom") ? 1 : 0);
    } else if (kind == gen::block_kind::kChiseledBookshelf) {
        // ChiseledBookShelfBlockEntity.saveAdditional: its books - a list, of none too - and the slot touched last
        items(chests_[ref->data].items, kBookshelfSlots);
        w.put_int("last_interacted_slot", chests_[ref->data].num[Chest::kLastSlot]);
    } else if (kind == gen::block_kind::kCampfire) {
        // CampfireBlockEntity.saveAdditional: what lies on it, how long each has cooked and how long it takes
        const Chest& c = chests_[ref->data];
        items(c.items, kCampfireSlots);
        w.put_int_array("CookingTimes", {c.num + Chest::kCookProgress, 4});
        w.put_int_array("CookingTotalTimes", {c.num + Chest::kCookTotal, 4});
    } else if (kind == gen::block_kind::kJukebox) {
        // JukeboxBlockEntity.saveAdditional: its disc, if it has one, and how long a song that plays has played
        const Chest& c = chests_[ref->data];
        if (!c.items[0].empty()) {
            w.begin_compound("RecordItem");
            item::stack_to_nbt(c.items[0], w);
            w.end_compound();
        }
        if (c.num[Chest::kSong] != 0) w.put_long("ticks_since_song_started", c.num[Chest::kSongTicks]);
        if (c.num[Chest::kHasPlaylist]) w.put_int("playlist_position", c.num[Chest::kPlaylist]);
    } else if (kind == gen::block_kind::kEnderChest) {
        // (EnderChestBlockEntity saves nothing of its own.)
    } else if (kind == gen::block_kind::kLectern) {
        // LecternBlockEntity.saveAdditional: its book and the page it is open at - of one that has a book
        const Chest& c = chests_[ref->data];
        if (!c.items[0].empty()) {
            w.begin_compound("Book");
            item::stack_to_nbt(c.items[0], w);
            w.end_compound();
            w.put_int("Page", c.num[Chest::kPage]);
        }
    } else if (kind == gen::block_kind::kBrewingStand) {
        // BrewingStandBlockEntity.saveAdditional, behind BaseContainerBlockEntity's lock and name
        kept_as_is("lock");
        kept_as_is("CustomName");
        const Chest& c = chests_[ref->data];
        w.put_int("BrewTime", c.num[Chest::kBrewTime]);
        w.put_int("total_brew_time", c.num[Chest::kBrewTotal]);
        items(c.items, kBrewingSlots);
        w.put_int("Fuel", c.num[Chest::kBrewFuel]);
        w.put_int("total_fuel", c.num[Chest::kBrewFuelTotal]);
        w.put_float("speed_multiplier", std::bit_cast<float>(static_cast<u32>(c.num[Chest::kBrewSpeed])));
    } else if (kind == gen::block_kind::kDecoratedPot) {
        // DecoratedPotBlockEntity.saveAdditional: its sherds, if any, and - "if (!trySaveLootTable(output))" - its stack, if any
        kept_as_is("sherds");
        if (kept_as_is("LootTable")) {
            kept_as_is("LootTableSeed");
        } else if (const ItemStack& held = chests_[ref->data].items[0]; !held.empty()) {
            w.begin_compound("item");
            item::stack_to_nbt(held, w);
            w.end_compound();
        }
    } else if (chest_kind(kind)) {  // ChestBlockEntity.saveAdditional: "if (!trySaveLootTable(output)) saveAllItems"
        kept_as_is("lock");         // BaseContainerBlockEntity.saveAdditional: lockKey.addToTag, CustomName
        kept_as_is("CustomName");
        const Chest& c = chests_[ref->data];
        if (c.crafter) w.put_int("crafting_ticks_remaining", c.crafting);  // CrafterBlockEntity.saveAdditional
        if (kept_as_is("LootTable"))
            kept_as_is("LootTableSeed");
        else
            items(c.items, Chest::kSlots);
        if (c.hopper) w.put_int("TransferCooldown", c.timer);  // HopperBlockEntity.saveAdditional
        if (c.crafter) {
            i32 shut[9];
            u32 n = 0;
            for (i32 i = 0; i < 9; ++i)
                if (c.disabled >> i & 1) shut[n++] = i;
            w.put_int_array("disabled_slots", {shut, n});
            w.put_int("triggered", c.triggered ? 1 : 0);
        }
    } else {  // AbstractFurnaceBlockEntity.saveAdditional
        kept_as_is("lock");
        kept_as_is("CustomName");
        const Furnace& f = furnaces_[ref->data];
        w.put_int("cooking_time_spent", f.cook);
        w.put_int("cooking_total_time", f.cook_total);
        w.put_int("lit_time_remaining", f.lit_remaining);
        w.put_int("lit_total_time", f.lit_total);
        w.put_float("speed_multiplier", f.speed);
        items(f.items, Furnace::kSlots);
        if (!kept_as_is("RecipesUsed")) {  // recipesUsed: a map that is always written
            w.begin_compound("RecipesUsed");
            w.end_compound();
        }
    }
    if (!kept_as_is("components")) {  // BlockEntity.components: a map that is always written
        w.begin_compound("components");
        w.end_compound();
    }
    w.put_string("id", world::block_entity_type_name(ref->type));  // saveMetadata
    w.put_int("x", x);
    w.put_int("y", y);
    w.put_int("z", z);
    w.end_compound();
    return Saved::kOk;
}

// ---------------------------------------------------------------------------- entities

Game::Saved Game::save_entity(u32 row, base::ByteBuf& out) {
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    write_saved(row, w, 0);
    w.end_compound();
    return Saved::kOk;
}

// The entries of one, into the compound that is open - and in those of who sits on it, and on those (`depth`: how far down it is
// already). A tag is no deeper than 512 (NbtAccounter), and a rider is two further down: who is past that is left out.
void Game::write_saved(u32 row, nbt::Writer& w, u32 depth) {
    const u32 slot = ents_.slot[row], type = ents_.type[row];
    const bool is_player = row < players_.size();
    const phys::Body* body =
        slot < movers_.size() && (movers_[slot].kind != gp::kMoverNone || is_player) ? &movers_[slot].body : nullptr;
    // ---- Entity.saveWithoutId
    const u32 on = vehicle_of(row);
    w.begin_list("Pos", nbt::kDouble, 3);  // "if (vehicle != null) new Vec3(vehicle.getX(), getY(), vehicle.getZ())"
    w.put_double(ents_.x[on == kNone ? row : on]);
    w.put_double(ents_.y[row]);
    w.put_double(ents_.z[on == kNone ? row : on]);
    w.begin_list("Motion", nbt::kDouble, 3);
    w.put_double(ents_.vx[row]);
    w.put_double(ents_.vy[row]);
    w.put_double(ents_.vz[row]);
    w.begin_list("Rotation", nbt::kFloat, 2);
    w.put_float(ents_.yaw[row]);
    w.put_float(ents_.pitch[row]);
    w.put_double("fall_distance", body ? body->fall_distance : 0.0);
    // What a tag said of it (entity::Cold), where it said anything.
    const entity::Cold none{};
    const entity::Cold* const told = ents_.cold(row);
    const entity::Cold& c = told ? *told : none;
    namespace cold = entity::cold;
    // remainingFireTicks: a player's rest at -getFireImmuneTicks()
    w.put_short("Fire", static_cast<i16>(fire_of(row)));
    w.put_short("Air", static_cast<i16>(ents_.air(row)));
    w.put_byte("OnGround", (ents_.flags[row] & entity::flag::kOnGround) != 0);
    w.put_byte("Invulnerable", (c.bits & cold::kInvulnerable) != 0);
    w.put_int("PortalCooldown", c.portal_cooldown);
    if (const i32 left = safe_for(row)) w.put_int("invulnerable_time", left);
    put_uuid(w, "UUID", ents_.uuid[row]);
    if (!c.name.empty()) w.put_raw("CustomName", static_cast<nbt::Type>(c.name[0]), {c.name.data() + 1, c.name.size() - 1});
    if (c.bits & cold::kNameVisible) w.put_byte("CustomNameVisible", 1);
    if (c.bits & cold::kSilent) w.put_byte("Silent", 1);
    // (What stands still because nothing here moves it has the flag too; that is not vanilla's NoGravity.)
    if ((ents_.flags[row] & entity::flag::kNoGravity) && (body || is_shot(slot) || is_cloud(slot) || is_item_spawner(slot)))
        w.put_byte("NoGravity", 1);
    if (c.bits & cold::kGlowing) w.put_byte("Glowing", 1);  // "if (hasGlowingTag)": not what an effect makes glow
    if (c.ticks_frozen > 0) w.put_int("TicksFrozen", c.ticks_frozen);
    if (!c.tags.empty()) {
        // Entity.tags is a HashSet: they are saved in the order of its buckets, which is the
        // order of a HashMap's keys - asked of the code that knows it (nbt::map_order).
        base::ByteBuf keys;
        nbt::Writer kw(keys);
        kw.root(nbt::kCompound);
        for (const std::string& t : c.tags) kw.put_byte(t, 1);
        kw.end_compound();
        nbt::Doc doc;
        std::vector<nbt::Tag> ordered;
        if (doc.parse({keys.data, keys.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
            nbt::map_order(doc.root(), ordered);
        w.begin_list("Tags", nbt::kString, static_cast<u32>(ordered.size()));
        for (const nbt::Tag t : ordered) w.put_string_raw(t.name());
    }
    if (!c.data.empty()) w.put_raw("data", nbt::kCompound, {c.data.data() + 1, c.data.size() - 1});

    const gen::entity_type::Info& info = gen::entity_type::kInfo[type];
    const bool is_item = slot < item_of_slot_.size() && item_of_slot_[slot] != kNone;
    const bool is_falling = slot < falling_.size() && falling_[slot].alive;
    const auto stack = [&](std::string_view name, const ItemStack& s) {
        w.begin_compound(name);
        item::stack_to_nbt(s, w);
        w.end_compound();
    };
    if (info.living) {  // ---- LivingEntity.addAdditionalSaveData
        const entity::Vitals hit = slot < movers_.size() ? movers_[slot].vitals : entity::Vitals{};
        w.put_float("Health", health(row));
        last_hurt_by_mob(row);  // (one that is dead by now is forgotten)
        write_hurt_by(row, w);
        w.put_short("HurtTime", hit.hurt_time);
        w.put_short("DeathTime", hit.death_time);
        w.put_float("AbsorptionAmount", ents_.absorption(row));
        w.put_int("current_impulse_context_reset_grace_time", is_player ? players_[row].impulse_grace : 0);
        if (is_player && players_[row].impulse) {  // Vec3.CODEC
            w.begin_list("current_explosion_impact_pos", nbt::kDouble, 3);
            for (const double at : {players_[row].impulse_x, players_[row].impulse_y, players_[row].impulse_z}) w.put_double(at);
        }
        write_attributes_tag(row, w);  // AttributeMap.pack: the instances that exist by now
        write_effects_tag(row, w);     // "if (!activeEffects.isEmpty())"
        w.put_byte("FallFlying", ((ents_.shared_flags[row] >> entity::shared_flag::kFallFlying) & 1) != 0);
        if (ents_.sleeping(row)) {  // "getSleepingPos().ifPresent(pos -> output.store("sleeping_pos", BlockPos.CODEC, pos))"
            const BlockPos bed = unpack_block_pos(ents_.sleeping_pos(row));
            w.put_int_array("sleeping_pos", {{bed.x, bed.y, bed.z}});
        }
        write_brain_tag(row, w);  // Brain.pack: the memories it keeps (server/mobs/brains.cpp)
        if (is_player) {          // EntityEquipment.CODEC: what is worn, by the slot's name; a player's is always written
            const Inventory& inv = players_[row].menu.inv;
            static constexpr struct {
                u32 index;
                std::string_view name;
            } kWorn[] = {{inv::kOffhand, "offhand"},
                         {inv::kFeet, "feet"},
                         {inv::kLegs, "legs"},
                         {inv::kChest, "chest"},
                         {inv::kHead, "head"}};
            w.begin_compound("equipment");
            for (const auto& e : kWorn)
                if (!inv.items[e.index].empty()) stack(e.name, inv.items[e.index]);
            w.end_compound();
        } else if (std::any_of(std::begin(c.worn), std::end(c.worn), [](const ItemStack& s) { return !s.empty(); })) {
            // ...and anybody else's only if there is something (EquipmentSlot's names, in its order).
            w.begin_compound("equipment");
            for (u32 slot_i = 0; slot_i < item::equip::kCount; ++slot_i)
                if (!c.worn[slot_i].empty()) stack(equipment::kSlotNames[slot_i], c.worn[slot_i]);
            w.end_compound();
        }
        Locator::write_icon(*this, row, w);  // "if (locatorBarIcon.hasData())"
    }
    if (info.mob) {                                     // ---- Mob
        const auto picks_up = hooks_of(type).picks_up;  // ("canPickUpLoot()": an allay's goes by what it holds)
        w.put_byte("CanPickUpLoot", picks_up ? picks_up(*this, row) : (c.bits & cold::kPickUpLoot) != 0);
        w.put_byte("PersistenceRequired", (c.bits & cold::kPersistent) != 0);
        equipment::write_drop_chances(c.drop_chance, w);  // (none where every slot's is DropChances.DEFAULT's)
        write_leash_tag(row, w);                          // `leash`, `home_radius`, `home_pos` (server/entities/leashes.cpp)
        if (!c.death_table.empty()) w.put_string("DeathLootTable", c.death_table);
        if (c.death_seed) w.put_long("DeathLootTableSeed", c.death_seed);
        w.put_byte("LeftHanded", (c.bits & cold::kLeftHanded) != 0);
        if (c.bits & cold::kNoAi) w.put_byte("NoAI", 1);
    }
    if (info.ageable) {  // ---- AgeableMob
        w.put_int("Age", age_of(row));
        w.put_int("ForcedAge", c.forced_age);
        w.put_byte("AgeLocked", (c.bits & cold::kAgeLocked) != 0);
    }
    // ---- Animal: its love; then Cow, Pig, Chicken: VariantUtils.writeVariant and the sound variant; MushroomCow: its
    // colour; Sheep: its wool; Chicken: its egg. (LoveCause is there only while someone's hand is remembered.)
    if (const ai::Mind* m = mind_of(slot); m && is_a(*m, mobs::kClassAnimal)) {
        w.put_int("InLove", love_time(row));
        if (Uuid cause; love_cause(row, cause)) {
            const i32 parts[4] = {
                static_cast<i32>(static_cast<u32>(cause.hi >> 32)), static_cast<i32>(static_cast<u32>(cause.hi)),
                static_cast<i32>(static_cast<u32>(cause.lo >> 32)), static_cast<i32>(static_cast<u32>(cause.lo))};
            w.put_int_array("LoveCause", parts);  // EntityReference.store: UUIDUtil.CODEC
        }
    }
    if (const entity::Variants v = entity::variants_of(type); v.data != entity::kNoData) {
        const bool mooshroom = type == gen::entity_type::kMooshroom;
        const u32 variant = c.variant ? c.variant - 1u : v.standard;
        if (variant < v.names.size()) w.put_string(mooshroom ? "Type" : "variant", v.names[variant]);
        const u32 sound = c.sound ? c.sound - 1u : v.sound_standard;
        if (v.sound_data != entity::kNoData && sound < v.sound_names.size()) w.put_string("sound_variant", v.sound_names[sound]);
        if (!c.stew.empty()) item::value_to_nbt(item::component::kSuspiciousStewEffects, c.stew, w, "stew_effects");
    }
    if (type == gen::entity_type::kSheep) {
        w.put_byte("Sheared", (c.wool & 16) != 0);
        w.put_byte("Color", static_cast<i8>(c.wool & 15));
    } else if (type == gen::entity_type::kChicken) {
        w.put_byte("IsChickenJockey", chicken_jockey(row));
        w.put_int("EggLayTime", egg_time(row));
    }
    write_armadillo_tag(row, w, true);   // ---- Armadillo: its state, its scute
    write_shulker_tag(row, w, true);     // ---- Shulker: its face, how far it is open, its colour
    write_snow_golem_tag(row, w, true);  // ---- SnowGolem: its pumpkin
    write_polar_bear_tag(row, w, true);  // ---- PolarBear: its anger
    write_iron_golem_tag(row, w, true);  // ---- IronGolem: who built it, its anger
    write_raider_tag(row, w, true);      // ---- PatrollingMonster, Raider, Vindicator
    write_camel_tag(row, w, true);       // ---- AbstractHorse and Camel: what it is at, when its pose changed
    if (entity::is_horse(type)) write_horse_tag(row, w, true);   // ---- AbstractHorse and the classes below it
    if (entity::is_tamable(type)) write_tame_tag(row, w, true);  // ---- TamableAnimal: whose it is, whether it sits
    if (entity::is_boat(type)) write_leash_tag(row, w), write_boat_tag(row, w, true);  // ---- AbstractBoat, AbstractChestBoat
    if (entity::is_cart(type)) write_cart_tag(row, w, true);  // ---- AbstractMinecart and the classes below it
    write_hoglin_tag(row, w, true);    // ---- Hoglin: whether it becomes a zoglin, how soon, whether it is hunted
    write_goat_tag(row, w, true);      // ---- Goat: whether it screams, its horns
    write_dragon_tag(row, w);          // ---- EnderDragon: what it is about, how long it has been dying
    write_creaking_tag(row, w);        // ---- Creaking: its heart
    write_monster_tag(row, w, true);   // ---- Zombie, Creeper
    write_own_tag(row, w, true);       // ---- what the hooks of its classes write
    write_bucketed_tag(row, w, true);  // ---- who goes into a bucket: what it is one of
    write_villager_tag(row, w);        // ---- Villager, ZombieVillager: of which kind it is, its trade, its level
    if (!c.unread.empty())
        w.put_raw({c.unread.data() + 1, c.unread.size() - 2});  // ---- what its class keeps and does nothing with
    if (is_item) {                                              // ---- ItemEntity
        const u32 k = item_of_slot_[slot];
        const i32 age = item_age(k), delay = item_pickup_delay(k);
        w.put_short("Health", item_health_[k]);
        w.put_short("Age", static_cast<i16>(age));
        w.put_short("PickupDelay", static_cast<i16>(delay));
        if (!(item_thrower_[k] == Uuid{})) put_uuid(w, "Thrower", item_thrower_[k]);
        if (c.has_taker) put_uuid(w, "Owner", c.taker);
        if (!ents_.item[row].empty()) stack("Item", ents_.item[row]);
    } else if (is_falling) {  // ---- FallingBlockEntity
        const Falling& f = falling_[slot];
        put_block_state(w, "BlockState", ents_.block_state[row]);
        w.put_int("Time", f.time);
        w.put_byte("DropItem", f.drop_item);
        w.put_byte("HurtEntities", f.hurts);
        w.put_float("FallHurtAmount", f.damage_per_distance);
        w.put_int("FallHurtMax", f.damage_max);
        w.put_byte("CancelDrop", f.cancel_drop);
    } else if (slot < orbs_.size() && orbs_[slot].alive) {  // ---- ExperienceOrb
        const Orb& orb = orbs_[slot];
        w.put_short("Health", orb.health);
        w.put_short("Age", static_cast<i16>(orb.age));
        w.put_short("Value", static_cast<i16>(ents_.fuse[row]));
        w.put_int("Count", orb.count);
    } else if (is_shot(slot) && shots_[slot].kind == kShotHook) {  // ---- FishingHook: "addAdditionalSaveData(output) {}"
    } else if (is_shot(slot)) {                                    // ---- Projectile, ThrowableItemProjectile, AbstractArrow
        const Shot& shot = shots_[slot];
        if (shot.kind != kShotEye) {  // (an EyeOfEnder is no Projectile)
            if (shot.has_owner) put_uuid(w, "Owner", shot.owner_uuid);
            if (shot.left_owner) w.put_byte("LeftOwner", 1);
            w.put_byte("HasBeenShot", shot.has_been_shot);
        }
        if (hurting_kind(shot.kind)) w.put_double("acceleration_power", fireball_power(row));  // AbstractHurtingProjectile
        if (shot.kind == kShotLargeFireball) w.put_byte("ExplosionPower", shot.explosion_power);
        if (shot.kind == kShotWitherSkull) w.put_byte("dangerous", ents_.dangerous(row));
        if (shot.kind == kShotBullet) {
            write_bullet_tag(slot, w);
        } else if (shot.kind == kShotRocket) {  // FireworkRocketEntity
            w.put_int("Life", shot.life);
            w.put_int("LifeTime", shot.lifetime);
            stack("FireworksItem", ents_.item[row]);
            w.put_byte("ShotAtAngle", (ents_.shot_flags[row] & entity::shot::kAtAngle) != 0);
        } else if (!arrow_kind(shot.kind)) {
            if (has_item(shot.kind)) stack("Item", ents_.item[row]);
        } else {
            w.put_short("life", static_cast<i16>(shot.arrow.life));
            if (shot.arrow.has_last_state) put_block_state(w, "inBlockState", shot.arrow.last_state);
            w.put_byte("shake", static_cast<i8>(shot.arrow.shake));
            w.put_byte("inGround", shot.arrow.in_ground);
            w.put_byte("pickup", static_cast<i8>(shot.pickup));
            w.put_double("damage", shot.base_damage);
            w.put_byte("crit", (ents_.shot_flags[row] & entity::shot::kCritical) != 0);
            w.put_byte("PierceLevel", static_cast<i8>(ents_.arrow_pierce(row)));
            w.put_string(
                "SoundEvent",
                gen::static_registry::kSoundEventNames[shot.sound == kNone ? u32{gen::sound::kEntityArrowHit} : shot.sound]);
            stack("item", ents_.item[row]);
            if (!shot.weapon.empty()) stack("weapon", shot.weapon);
            if (shot.kind == kShotSpectral) w.put_int("Duration", shot.glow);  // SpectralArrow
            if (shot.kind == kShotTrident) w.put_byte("DealtDamage", shot.dealt_damage);
        }
    } else if (is_cloud(slot)) {  // ---- AreaEffectCloud
        write_cloud_tag(slot, w);
    } else if (is_item_spawner(slot)) {  // ---- OminousItemSpawner
        write_item_spawner_tag(slot, w);
    } else if (type == gen::entity_type::kTnt) {  // ---- PrimedTnt
        w.put_short("fuse", static_cast<i16>(ents_.fuse[row]));
        put_block_state(w, "block_state", gen::block::kTnt);
        if (const entity::Ref* const lit = tnt_lit_.find(slot)) put_uuid(w, "owner", lit->id);
    } else if (entity::is_attached(type)) {  // ---- BlockAttachedEntity, ItemFrame, Painting, Cushion
        write_hung_tag(row, w);
    } else if (type == gen::entity_type::kEndCrystal) {  // ---- EndCrystal
        write_crystal_tag(row, w);
    } else if (type == gen::entity_type::kEvokerFangs) {  // ---- EvokerFangs
        write_fangs_tag(row, w);
    } else if (type == gen::entity_type::kArmorStand) {  // ---- ArmorStand
        w.put_byte("Invisible", (c.bits & cold::kInvisible) != 0);
        w.put_byte("Small", 0);
        w.put_byte("ShowArms", (c.bits & cold::kShowArms) != 0);
        w.put_int("DisabledSlots", c.disabled_slots);
        w.put_byte("NoBasePlate", (c.bits & cold::kNoBasePlate) != 0);
        // ArmorStandPose: the rotations that are not what a stand has by itself.
        static constexpr float kDefault[6][3] = {{0, 0, 0}, {0, 0, 0}, {-10, 0, -10}, {-15, 0, 10}, {-1, 0, -1}, {1, 0, 1}};
        static constexpr std::string_view kPose[6] = {"Head", "Body", "LeftArm", "RightArm", "LeftLeg", "RightLeg"};
        w.begin_compound("Pose");
        for (u32 i = 0; i < 6; ++i) {
            if (!(c.posed & (1u << i)) || std::equal(c.pose[i], c.pose[i] + 3, kDefault[i])) continue;
            w.begin_list(kPose[i], nbt::kFloat, 3);
            for (const float f : c.pose[i]) w.put_float(f);
        }
        w.end_compound();
    }
    if (is_player) {
        // ---- Player, ServerPlayer: what of theirs there is here - the inventory, the hand, the
        // abilities of creative mode, the dimension.
        const Player& p = players_[row];
        const Inventory& inv = p.menu.inv;
        u32 held = 0;
        for (u32 i = 0; i < inv::kItems; ++i) held += !inv.items[i].empty();
        w.begin_list("Inventory", held ? nbt::kCompound : nbt::kEnd, held);
        for (u32 i = 0; i < inv::kItems; ++i) {
            if (inv.items[i].empty()) continue;
            w.put_byte("Slot", static_cast<i8>(i));
            item::stack_to_nbt(inv.items[i], w);
            w.end_compound();
        }
        w.put_int("SelectedItemSlot", inv.selected);
        // Player.addAdditionalSaveData: its experience, the enchanting table's seed and its score
        w.put_float("XpP", p.xp.progress);
        w.put_int("XpLevel", p.xp.level);
        w.put_int("XpTotal", p.xp.total);
        w.put_int("XpSeed", p.enchant_seed);
        w.put_int("Score", ents_.score(row));
        // FoodData.addAdditionalSaveData
        w.put_int("foodLevel", p.food.level);
        w.put_int("foodTickTimer", p.food.timer);
        w.put_float("foodSaturationLevel", p.food.saturation);
        w.put_float("foodExhaustionLevel", p.food.exhaustion);
        w.begin_compound("abilities");  // Abilities.Packed
        const Abilities ab = p.abilities();
        w.put_byte("invulnerable", (ab.flags & Abilities::kInvulnerable) != 0);
        w.put_byte("flying", p.flying);
        w.put_byte("mayfly", (ab.flags & Abilities::kMayFly) != 0);
        w.put_byte("instabuild", (ab.flags & Abilities::kInstabuild) != 0);
        w.put_byte("mayBuild", ab.may_build);
        w.put_float("flySpeed", 0.05f);
        w.put_float("walkSpeed", 0.1f);
        w.end_compound();
        w.begin_compound("warden_spawn_tracker");  // WardenSpawnTracker.CODEC
        w.put_int("ticks_since_last_warning", p.warnings.since);
        w.put_int("warning_level", p.warnings.level);
        w.put_int("cooldown_ticks", p.warnings.cooldown);
        w.end_compound();
        if (p.has_raid_omen_at) {  // "output.storeNullable("raid_omen_position", BlockPos.CODEC, raidOmenPosition)"
            const i32 at[3] = {p.raid_omen_at.x, p.raid_omen_at.y, p.raid_omen_at.z};
            w.put_int_array("raid_omen_position", at);
        }
        // ServerPlayer.storeGameTypes
        w.put_int("playerGameType", static_cast<i32>(p.mode));
        if (p.prev_mode >= 0) w.put_int("previousPlayerGameType", p.prev_mode);
        if (const u32 root = ents_.riding.root(slot); on != kNone && only_player_on(root) == row) {  // saveParentVehicle
            w.begin_compound("RootVehicle");
            put_uuid(w, "Attach", ents_.uuid[on]);
            w.begin_compound("Entity");
            w.put_string("id", gen::entity_type::kNames[ents_.type[ents_.by_slot(root)]]);
            write_saved(ents_.by_slot(root), w, depth + 2);
            w.end_compound();
            w.end_compound();
        }
        w.put_string("Dimension", dim_.name);
        // "output.store("post_effects", Codec.list(Identifier.CODEC), this.postEffects)"
        w.begin_list("post_effects", p.post_effects.empty() ? nbt::kEnd : nbt::kString, static_cast<u32>(p.post_effects.size()));
        for (const std::string& effect : p.post_effects) w.put_string(effect);
        static constexpr std::string_view kShoulders[2] = {"ShoulderEntityLeft", "ShoulderEntityRight"};
        for (u32 side = 0; side < 2; ++side)  // "if (!getShoulderEntityLeft().isEmpty())" (its first byte is that of a compound)
            if (const std::vector<u8>& who = p.shoulders[side].tag; UNLIKELY(!who.empty()))
                w.put_raw(kShoulders[side], nbt::kCompound, {who.data() + 1, who.size() - 1});
        if (p.has_death_pos) {  // Player: "lastDeathLocation.ifPresent(pos -> output.store("LastDeathLocation", GlobalPos.CODEC,
                                // pos))"
            w.begin_compound("LastDeathLocation");
            w.put_string("dimension", kDimensions[p.death_dimension].name);
            const i32 pos[3] = {p.death_pos.x, p.death_pos.y, p.death_pos.z};
            w.put_int_array("pos", pos);
            w.end_compound();
        }
        if (p.respawn.set) {  // ServerPlayer.RespawnConfig.CODEC: LevelData.RespawnData's entries, and `forced` when it is
            w.begin_compound("respawn");
            w.put_string("dimension", kDimensions[p.respawn.dimension].name);
            const i32 pos[3] = {p.respawn.pos.x, p.respawn.pos.y, p.respawn.pos.z};
            w.put_int_array("pos", pos);
            w.put_float("yaw", p.respawn.yaw);
            w.put_float("pitch", p.respawn.pitch);
            if (p.respawn.forced) w.put_byte("forced", 1);
            w.end_compound();
        }
        // NbtPredicate.getEntityTagToCompare
        if (!inv.selected_item().empty()) stack("SelectedItem", inv.selected_item());
    }
    // "if (isVehicle())": who sits on it, each with all of this and its id (saveAsPassenger) - but a player.
    constexpr u32 kDeepest = 500;
    if (LIKELY(!is_vehicle(row)) || depth + 2 > kDeepest) return;
    std::vector<u32> riders;
    for (const u32 who : ents_.riding.passengers(slot))
        if (ents_.by_slot(who) >= players_.size()) riders.push_back(ents_.by_slot(who));
    if (riders.empty()) return;
    w.begin_list("Passengers", nbt::kCompound, static_cast<u32>(riders.size()));
    for (const u32 who : riders) {
        w.put_string("id", gen::entity_type::kNames[ents_.type[who]]);
        write_saved(who, w, depth + 2);
        w.end_compound();
    }
}

}  // namespace server
