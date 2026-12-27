// SPDX-License-Identifier: GPL-3.0-or-later
// /enchant: EnchantCommand (26.3). What lies in the main hand of whoever lives gets the enchantment, if it is one for it and goes
// with what the stack has - which it does not with itself: nothing is ever raised this way. Of one target that cannot be the
// line says why; of many it goes on.
#include "server/commands/assorted.hpp"
#include "server/items/loot.hpp"
#include "server/items/slots.hpp"

#include <algorithm>

#include PROTO_GEN_RECIPES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using cmd::Invocation;
using text::Color;
using text::Text;

namespace {

namespace enchantment = proto::reg::enchantment;

constexpr i32 kMainHand = 98;  // "weapon.mainhand": EquipmentSlot.MAINHAND.getIndex(98)

Text tr(std::string_view key) { return Text::translatable(key); }

// Enchantment.getFullname: grey, a curse red - and its level, but for the first of one that has no other. (An enchantment's
// `description` is this key for each of them.)
Text full_name(u32 which, i32 level) {
    std::string key = "enchantment.";
    key += enchantment::names()[which];
    std::replace(key.begin(), key.end(), ':', '.');
    const auto& curses = proto::gen::recipe::kCurses;  // EnchantmentTags.CURSE
    const bool curse = std::find(std::begin(curses), std::end(curses), which) != std::end(curses);
    Text name = tr(key).color(curse ? Color::kRed : Color::kGray);
    if (level != 1 || loot::enchantment_max_level(which) != 1)
        name.append(Text::literal(" ")).append(tr("enchantment.level." + std::to_string(level)));
    return name;
}

// EnchantmentHelper.isEnchantmentCompatible(getEnchantmentsForCrafting(item).keySet(), enchantment). (Those that an enchanted
// book stores are not looked at: no enchantment is for one, which was asked before this.)
bool goes_with(const ItemStack& stack, u32 which) {
    for (u32 has = 0; has < enchantment::count(); ++has)
        if (stack.enchantment_level(has) > 0 && !loot::enchantments_compatible(has, which)) return false;
    return true;
}

}  // namespace

bool Game::Assorted::enchant(Invocation& in, const std::vector<u32>& slots, u32 given, Tally& out) {
    Game& g = in.game;
    const u32 which = static_cast<u32>(in.integer("enchantment"));
    const i32 level = in.integer("level", 1);
    if (const i32 most = static_cast<i32>(loot::enchantment_max_level(which)); level > most)
        return in.fail(tr("commands.enchant.failed.level").arg(level).arg(most));
    const bool one = given == 1;
    for (const u32 slot : slots) {
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone) continue;
        if (!g.living(row)) {
            if (one) return in.fail(tr("commands.enchant.failed.entity").arg(g.display_name(row).plain()));
            continue;
        }
        Slots::OfEntity its(g, slot);
        ItemStack stack = its.get(kMainHand);
        if (stack.empty()) {
            if (one) return in.fail(tr("commands.enchant.failed.itemless").arg(g.display_name(row).plain()));
            continue;
        }
        if (!loot::enchantment_supports(which, stack.item()) || !goes_with(stack, which)) {
            if (one) return in.fail(tr("commands.enchant.failed.incompatible").arg(item_hover_name(stack).plain()));
            continue;
        }
        // "item.enchant(enchantmentHolder, level)": in the stack as it lies there; of level nought nothing, and it is counted.
        loot::enchant_stack(stack, which, level);
        if (!its.changed_within(kMainHand, std::move(stack))) {  // (Game::may_carry)
            if (one) return in.fail(Text::literal("That is more than somebody can carry on this server"));
            continue;
        }
        if (++out.count == 1 && out.words)
            out.words->single =
                tr("commands.enchant.success.single").arg(full_name(which, level)).arg(g.display_name(g.ents_.by_slot(slot)));
    }
    if (!out.words) return true;
    out.words->multiple = tr("commands.enchant.success.multiple").arg(full_name(which, level)).arg(Text::kHole);
    out.words->failed = tr("commands.enchant.failed");
    return true;
}

}  // namespace server
