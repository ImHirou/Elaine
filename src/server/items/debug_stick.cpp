// SPDX-License-Identifier: GPL-3.0-or-later
// The debug stick: one property of a block after another, one value of it after another.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   DebugStickItem (canDestroyBlock, useOn, handleInteraction, cycleState, getRelative), DebugStickState.withProperty,
//   Util (findNextInIterable, findPreviousInIterable)
//
// The left button on a block chooses the next of its properties, the right one gives the chosen one its next value - with the
// sneak key the one before. What was chosen of which block is a component of the stack (DEBUG_STICK_STATE: a tag, the block's
// name to the property's). It is for whoever may use a game master's blocks: an operator in creative mode.
//
// Where this differs from vanilla, knowingly: a state of a block that this server cannot simulate (rule 9: what no hand places
// and no /setblock sets) is not made. Such a block is in the world only where an import brought it, and it stays as it came.
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/command.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using text::Text;
using world::BlockState;
namespace comp = item::component;
using State = item::Patches::State;

namespace {

constexpr u32 kNoProperty = ~0u;

// Util.findNextInIterable, findPreviousInIterable: of `n` in a row the one behind `at`, or before it - round the ends; of
// none (kNoProperty) the first, or the last.
u32 relative(u32 n, u32 at, bool backward) {
    if (at == kNoProperty) return backward ? n - 1 : 0;
    return backward ? (at == 0 ? n - 1 : at - 1) : (at + 1 == n ? 0 : at + 1);
}

// DebugStickState.properties().get(block): which of the block's properties the stack has chosen, kNoProperty for none.
u32 chosen(const item::Patches::Found& state, u32 block) {
    nbt::Doc doc;
    if (doc.parse(state.value, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return kNoProperty;
    const nbt::Tag name = doc.root().get(world::block_name(block));
    if (name.type != nbt::kString) return kNoProperty;
    for (u32 i = 0; i < world::block_property_count(block); ++i)
        if (world::block_property(block, i).name == name.str()) return i;
    return kNoProperty;
}

// ItemStack.set(DEBUG_STICK_STATE, state.withProperty(block, property))
ItemStack with_property(const ItemStack& stack, const item::Patches::Found& state, u32 block, std::string_view property) {
    nbt::Doc doc;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    const std::string_view name = world::block_name(block);
    if (doc.parse(state.value, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && doc.root().type == nbt::kCompound)
        for (const nbt::Tag e : doc.root().entries())
            if (e.name() != name) w.put_raw(e.name(), e.type, e.bytes());
    w.put_string(name, property);
    w.end_compound();
    base::ByteBuf value;
    nbt::Doc made;
    if (made.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        item::tag_component(comp::kDebugStickState, made.root(), value) != item::Verdict::kOk)
        return stack;
    item::PatchBuilder patch(stack.patch());
    patch.set(comp::kDebugStickState, {value.data, value.len});
    item::PatchId id = 0;
    if (patch.build(id) != item::Verdict::kOk) return stack;
    return ItemStack(stack.item(), stack.count(), item::sanitized(stack.item(), id));
}

}  // namespace

// DebugStickItem.handleInteraction. `cycle`: the right button. False: nothing came of it (useOn: FAIL).
bool Game::use_debug_stick(u32 pi, u32 hand, BlockPos pos, bool cycle) {
    Player& p = players_[pi];
    if (!(p.instabuild() && p.level >= cmd::kGamemasters)) return false;  // canUseGameMasterBlocks
    ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const BlockState state = state_for_client(pos);
    const u32 block = world::block_of(state);
    const u32 properties = world::block_property_count(block);
    // "message(player, Component.translatable(this.descriptionId + ...))": over the hotbar
    const auto say = [&](const char* key) { return Text::translatable(std::string("item.minecraft.debug_stick.") + key); };
    if (properties == 0) {
        system_message(pi, say("empty").arg(std::string(world::block_name(block))), true);
        return false;
    }
    const item::Patches::Found sticks = item::effective(held, comp::kDebugStickState);
    if (sticks.state != State::kSet) return false;
    u32 which = chosen(sticks, block);
    const bool backward = p.shift;  // isSecondaryUseActive
    if (!cycle) {
        if (!may_use(pi, held)) return false;
        which = relative(properties, which, backward);
        const world::BlockProperty property = world::block_property(block, which);
        held = with_property(held, sticks, block, property.name);
        touch_inventory(pi);
        const u32 value = (state - world::block_info(block).first_state) / property.stride % property.values.size();
        system_message(pi, say("select").arg(std::string(property.name)).arg(std::string(property.values[value])), true);
        return true;
    }
    if (which == kNoProperty) which = 0;  // "properties.iterator().next()"
    const world::BlockProperty property = world::block_property(block, which);
    const u32 n = static_cast<u32>(property.values.size());
    const u32 value = (state - world::block_info(block).first_state) / property.stride % n, next = relative(n, value, backward);
    const BlockState made =
        static_cast<BlockState>(state + (static_cast<i32>(next) - static_cast<i32>(value)) * static_cast<i32>(property.stride));
    // (Rule 9: a block that no hand places and no /setblock sets.)
    const u32 flags = world::block_info(block).flags;
    if ((flags & world::block_flag::kPlaceMask) == world::block_flag::kPlaceNone && !(flags & world::block_flag::kSettable))
        return false;
    set_block(pos, made, kUpdateClients | kUpdateKnownShape);  // "level.setBlock(pos, newState, 18)"
    system_message(pi, say("update").arg(std::string(property.name)).arg(std::string(property.values[next])), true);
    return true;
}

}  // namespace server
