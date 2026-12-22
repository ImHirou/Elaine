// SPDX-License-Identifier: GPL-3.0-or-later
// The anvil: what its menu makes of the two stacks on it, and what that costs.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   AnvilMenu (createResult, setItemName, validateName, mayPickup, onTake, calculateIncreasedRepairCost),
//   ItemCombinerMenu (its slots and quickMoveStack are server/items/inventory.cpp's), AnvilBlock (useWithoutItem,
//   getStateForPlacement, damage), EnchantmentHelper (canStoreEnchantments, getEnchantmentsForCrafting,
//   setEnchantments), ServerGamePacketListenerImpl.handleRenameItem, StringUtil (filterText, isBlank)
//
// The menu's half is plain data, as the rest of server::Menu: the two stacks, the result, the cost. What taking
// the result does to the world - the levels, the anvil that chips - is an Effect the game acts on.
//
// Two enchantments on a stack are in vanilla in the order of a map by identity; here by id (as server/items/loot.cpp
// writes them), and what the second stack adds is gone through in that order too - which only the cost of a
// stack of several that is given several enchantments could tell ("price = 40", whatever was added before).
//
// What is NOT here:
//   * the text filter a name goes through (ServerPlayer.getTextFilter: a server without one passes everything);
//   * the statistic (INTERACT_WITH_ANVIL).
#include "item/codec.hpp"
#include "item/tool.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace comp = item::component;

namespace {

constexpr i32 kTooExpensive = 40;  // "cost >= 40": nobody but a creative player takes it
constexpr float kChipChance = 0.12f;
constexpr u32 kAnvilBreak = 1029, kAnvilUse = 1030;  // LevelEvent.SOUND_ANVIL_BROKEN, SOUND_ANVIL_USED

using State = item::Patches::State;

// ItemEnchantments as a component's value has it - count, then (enchantment, level) - by enchantment.
struct Enchantments {
    static constexpr u32 kMost = 64;
    u16 id[kMost];
    i32 level[kMost];
    u32 n = 0;

    explicit Enchantments(const item::Patches::Found& found) {
        if (found.state != State::kSet) return;
        const u8* p = found.value.data();
        const u8* const end = p + found.value.size();
        u32 count = 0;
        p += get_varint_slow(p, end, count);
        for (u32 i = 0; i < count && n < kMost; ++i) {
            u32 e = 0, lv = 0;
            p += get_varint_slow(p, end, e);
            p += get_varint_slow(p, end, lv);
            set(e, static_cast<i32>(lv));
        }
    }
    i32 get(u32 e) const {
        for (u32 i = 0; i < n; ++i)
            if (id[i] == e) return level[i];
        return 0;
    }
    // ItemEnchantments.Mutable.set: a level of nought or less takes the enchantment away.
    void set(u32 e, i32 lv) {
        u32 at = 0;
        while (at < n && id[at] < e) ++at;
        const bool there = at < n && id[at] == e;
        if (lv <= 0) {
            if (!there) return;
            std::copy(id + at + 1, id + n, id + at), std::copy(level + at + 1, level + n, level + at);
            --n;
            return;
        }
        if (!there) {
            if (n == kMost) return;
            std::copy_backward(id + at, id + n, id + n + 1), std::copy_backward(level + at, level + n, level + n + 1);
            ++n;
            id[at] = static_cast<u16>(e);
        }
        level[at] = std::min(lv, 255);  // (ItemEnchantments.Mutable.set: "Math.min(level, 255)")
    }
};

// EnchantmentHelper.getComponentType: an enchanted book keeps them as what it stores.
u32 enchantments_type(const ItemStack& s) {
    return s.item() == gen::item::kEnchantedBook ? comp::kStoredEnchantments : comp::kEnchantments;
}

// DataComponentHolder.set / remove on a stack: its patch with the component set, or as the item has it.
void set_component(ItemStack& s, u32 type, std::span<const u8> value) {
    item::PatchBuilder patch(s.patch());
    patch.set(type, value);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), item::sanitized(s.item(), id));
}
void set_number(ItemStack& s, u32 type, i32 v) {
    u8 value[16];  // (put_varint stores eight bytes, whatever the number's length)
    set_component(s, type, {value, static_cast<usize>(put_varint(value, static_cast<u32>(v)) - value)});
}
// (No item has a CUSTOM_NAME of its own: taking it away is the patch without it.)
void remove_custom_name(ItemStack& s) {
    if (!s.patch()) return;
    item::PatchBuilder patch(s.patch());
    patch.erase(comp::kCustomName);
    item::PatchId id = 0;
    if (patch.build(id) == item::Verdict::kOk) s = ItemStack(s.item(), s.count(), item::sanitized(s.item(), id));
}

// getOrDefault(REPAIR_COST, 0)
i32 repair_cost(const ItemStack& s) {
    if (s.empty()) return 0;
    const item::Patches::Found f = item::effective(s, comp::kRepairCost);
    u32 v = 0;
    if (f.state == State::kSet) get_varint_slow(f.value.data(), f.value.data() + f.value.size(), v);
    return static_cast<i32>(v);
}

// ItemStack.setDamageValue
void set_damage(ItemStack& s, i32 v) { set_number(s, comp::kDamage, std::clamp(v, 0, item::max_damage(s))); }

// ItemStack.isValidRepairItem: the stack's REPAIRABLE - its item's, unless its patch took that away - names the
// other's item.
bool valid_repair_item(const ItemStack& s, const ItemStack& with) {
    if (s.has_patch() && item::patches().find(s.patch(), comp::kRepairable).state == State::kRemoved) return false;
    return loot::repairs(s.item(), with.item());
}

// StringUtil.isWhitespace of a code point: Character.isWhitespace or isSpaceChar - the separators of Unicode,
// and the controls that part words (which a name never has: filterText took them out).
bool whitespace(u32 c) {
    return (c >= 9 && c <= 13) || (c >= 28 && c <= 32) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}
// StringUtil.isBlank
bool blank(std::string_view s) {
    for (usize i = 0; i < s.size();) {
        const u8 b = static_cast<u8>(s[i]);
        const u32 len = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
        u32 c = len == 1 ? b : b & (0xFFu >> (len + 1));
        for (u32 k = 1; k < len && i + k < s.size(); ++k) c = (c << 6) | (static_cast<u8>(s[i + k]) & 0x3F);
        if (!whitespace(c)) return false;
        i += len;
    }
    return true;
}

}  // namespace

// AnvilBlock.damage: an anvil chipped, a chipped one damaged - turned as it was - and a damaged one no more.
BlockState damaged_anvil(BlockState state) {
    const u32 block = world::block_of(state);
    const u32 turned = state - world::block_info(block).first_state;
    if (block == world::block_of(gen::block::kAnvil)) return static_cast<BlockState>(gen::block::kChippedAnvil + turned);
    if (block == world::block_of(gen::block::kChippedAnvil)) return static_cast<BlockState>(gen::block::kDamagedAnvil + turned);
    return world::Section::kNoState;
}

// ---------------------------------------------------------------------------- the menu

// AnvilMenu.createResult: what the two stacks make, and the levels that costs - at every change of either, and of
// the name.
void Menu::anvil_changed(const Ctx& cx) {
    works(anvil_, 2);
    const ItemStack& input = anvil_[0];
    const auto nothing = [&] {
        anvil_result_ = {};
        anvil_cost_ = 0;
    };
    anvil_only_renaming_ = false;
    anvil_cost_ = 1;
    i32 price = 0, naming = 0;
    i64 tax = 0;
    // EnchantmentHelper.canStoreEnchantments: the stack has the component its enchantments go into at all.
    if (input.empty() || item::effective(input, enchantments_type(input)).state != State::kSet) return nothing();
    ItemStack result = input;
    const ItemStack& addition = anvil_[1];
    Enchantments enchantments(item::effective(result, enchantments_type(result)));
    tax += static_cast<i64>(repair_cost(input)) + repair_cost(addition);
    anvil_repair_count_ = 0;
    if (!addition.empty()) {
        const bool book = item::effective(addition, comp::kStoredEnchantments).state == State::kSet;
        if (result.damageable() && valid_repair_item(input, addition)) {
            // What it is made of mends it, a quarter of what it can take for each piece.
            i32 repair = std::min(item::damage_value(result), item::max_damage(result) / 4);
            if (repair <= 0) return nothing();
            u32 count = 0;
            for (; repair > 0 && count < addition.count(); ++count) {
                set_damage(result, item::damage_value(result) - repair);
                ++price;
                repair = std::min(item::damage_value(result), item::max_damage(result) / 4);
            }
            anvil_repair_count_ = count;
        } else {
            if (!book && (result.item() != addition.item() || !result.damageable())) return nothing();
            if (result.damageable() && !book) {
                // Two of a kind: what both have left, and twelve in a hundred besides.
                const i32 left = item::max_damage(input) - item::damage_value(input);
                const i32 more =  // (ints that wrap: a stack's max_damage may be any)
                    java_add(item::max_damage(addition) - item::damage_value(addition),
                             java_mul(item::max_damage(result), 12) / 100);
                const i32 damage = std::max(java_sub(item::max_damage(result), java_add(left, more)), 0);
                if (damage < item::damage_value(result)) {
                    set_damage(result, damage);
                    price += 2;
                }
            }
            const Enchantments added(item::effective(addition, enchantments_type(addition)));
            bool any_fits = false, any_does_not = false;
            for (u32 i = 0; i < added.n; ++i) {
                const u32 e = added.id[i];
                const i32 has = enchantments.get(e);
                i32 level = has == added.level[i] ? added.level[i] + 1 : std::max(added.level[i], has);
                bool fits = loot::enchantment_supports(e, input.item());
                if (cx.creative || input.item() == gen::item::kEnchantedBook) fits = true;
                for (u32 k = 0; k < enchantments.n; ++k) {
                    if (enchantments.id[k] != e && !loot::enchantments_compatible(e, enchantments.id[k])) {
                        fits = false;
                        ++price;
                    }
                }
                if (!fits) {
                    any_does_not = true;
                    continue;
                }
                any_fits = true;
                level = std::min(level, static_cast<i32>(loot::enchantment_max_level(e)));
                enchantments.set(e, level);
                i32 fee = static_cast<i32>(loot::enchantment_anvil_cost(e));
                if (book) fee = std::max(1, fee / 2);
                price += fee * level;
                if (input.count() > 1) price = kTooExpensive;
            }
            if (any_does_not && !any_fits) return nothing();
        }
    }
    // The name: none, or a blank one, takes the stack's own away; another than it shows is its name.
    if (!anvil_named_ || blank(anvil_name_)) {
        if (item::effective(input, comp::kCustomName).state == State::kSet) {
            naming = 1;
            price += naming;
            remove_custom_name(result);
        }
    } else if (anvil_name_ != item_hover_name(input).plain()) {
        naming = 1;
        price += naming;
        base::ByteBuf name;
        text::Text::literal(anvil_name_).encode(name);
        set_component(result, comp::kCustomName, {name.data, name.len});
    }
    anvil_cost_ = price <= 0 ? 0 : static_cast<i32>(std::clamp<i64>(tax + price, 0, 0x7FFFFFFF));
    if (price <= 0) result = {};
    if (naming == price && naming > 0) {  // a name alone is never too dear
        if (anvil_cost_ >= kTooExpensive) anvil_cost_ = kTooExpensive - 1;
        anvil_only_renaming_ = true;
    }
    if (anvil_cost_ >= kTooExpensive && !cx.creative) result = {};
    if (!result.empty()) {
        i32 base = std::max(repair_cost(result), repair_cost(addition));
        // calculateIncreasedRepairCost - but for a name alone: the next work on it costs twice as much and one.
        if (naming != price || naming == 0) base = static_cast<i32>(std::min<i64>(static_cast<i64>(base) * 2 + 1, 0x7FFFFFFF));
        set_number(result, comp::kRepairCost, base);
        u8 value[8 + Enchantments::kMost * 8 + 16];
        u8* p = put_varint(value, enchantments.n);
        for (u32 i = 0; i < enchantments.n; ++i)
            p = put_varint(put_varint(p, enchantments.id[i]), static_cast<u32>(enchantments.level[i]));
        set_component(result, enchantments_type(result), {value, static_cast<usize>(p - value)});
    }
    anvil_result_ = std::move(result);
}

// AnvilMenu.onTake: the levels are paid, what mended the stack is used up - or all of the second stack, unless
// only a name was given - and the first is gone.
void Menu::anvil_taken(const Ctx& cx) {
    cx.fx.push_back(Effect::anvil_taken(anvil_cost_));
    ItemStack& addition = anvil_[1];
    if (anvil_repair_count_ > 0) {
        if (!addition.empty() && addition.count() > anvil_repair_count_)
            addition.shrink(anvil_repair_count_);
        else
            addition = {};
    } else if (!anvil_only_renaming_) {
        addition = {};
    }
    anvil_[0] = {};
    // (Each of those is a setItem, which makes the result anew; the last one finds nothing on the anvil.)
    anvil_changed(cx);
}

// AnvilMenu.setItemName, with validateName: StringUtil.filterText - no control characters, no section sign - and
// no more than fifty characters.
bool Menu::rename(std::string_view name, const Ctx& cx) {
    if (kind_ != Kind::kAnvil) return false;
    std::string filtered;
    filtered.reserve(name.size());
    for (usize i = 0; i < name.size(); ++i) {
        const u8 c = static_cast<u8>(name[i]);
        if (c < 0x20 || c == 0x7F) continue;
        if (c == 0xC2 && i + 1 < name.size() && static_cast<u8>(name[i + 1]) == 0xA7) {
            ++i;
            continue;
        }
        filtered.push_back(static_cast<char>(c));
    }
    if (utf16_length(filtered) > kMaxNameLength) return false;
    if (anvil_named_ && filtered == anvil_name_) return false;
    anvil_named_ = true;
    anvil_name_ = std::move(filtered);
    // (What it does to the stack in the result slot is done again by createResult.)
    anvil_changed(cx);
    return true;
}

// ---------------------------------------------------------------------------- the game's side

// AnvilBlock.getStateForPlacement: a quarter turn from the way its placer looks ("getHorizontalDirection().getClockWise()").
BlockState Game::anvil_for_placement(u32 pi, const world::BlockInfo& block) const {
    static constexpr u8 kClockwise[6] = {0, 0, world::kEast, world::kWest, world::kNorth, world::kSouth};
    return static_cast<BlockState>(block.first_state + (kClockwise[horizontal_direction(ents_.yaw[pi])] - world::kNorth));
}

// AnvilBlock.useWithoutItem: its menu, for the main hand.
Game::Used Game::use_anvil(u32 pi, BlockPos pos, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    open_menu(pi, Menu::Kind::kAnvil, gen::menu::kAnvil, title_anvil_, 0);
    players_[pi].open_pos = pos;
    return Used::kSuccess;
}

// handleRenameItem: the name of what the anvil that is open makes - and createResult's broadcastChanges: the
// result and its cost go out at once.
void Game::on_rename_item(u32 pi, std::string_view name) {
    Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kAnvil || !menu_still_valid(pi)) return;
    // Each name makes the result anew, with all its components. (Not this one: its client has made it for itself, AnvilMenu's
    // setItemName, and is shown what there is.)
    if (!may_work(p, -1)) return owe_menu(pi);
    if (!p.menu.rename(name, menu_ctx(pi))) return;
    apply_effects(pi);
    tell_menu(pi);
}

// AnvilMenu.onTake, of the player and of the block: the levels go - not a creative player's - and the anvil is
// heard; twelve times in a hundred it is the worse for it, and one that was damaged breaks.
void Game::anvil_taken(u32 pi, i32 cost) {
    const Player& p = players_[pi];
    const bool creative = p.instabuild();
    const BlockPos pos = p.open_pos;
    if (!creative) give_experience_levels(pi, -cost);
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (!creative && world::block_info_of(state).kind == block_kind::kAnvil && random_float() < kChipChance) {
        if (const BlockState worse = damaged_anvil(state); worse == world::Section::kNoState) {
            remove_block(pos);
            level_event(kAnvilBreak, pos, 0);
        } else {
            set_block(pos, worse, kUpdateClients);
            level_event(kAnvilUse, pos, 0);
        }
    } else {
        level_event(kAnvilUse, pos, 0);
    }
}

}  // namespace server
