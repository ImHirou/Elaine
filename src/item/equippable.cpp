// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/equippable.hpp"

#include "item/combat.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace item {

namespace component = proto::gen::component;

namespace {

// Equippable as its StreamCodec writes it: the slot, how it sounds, how it looks and what is before its wearer's eyes (a
// client's), whom it is made for, five yes or no, and how it sounds as it is shorn off.
struct Said {
    bool sets = false;  // the patch sets it: only then the rest means anything
    Sound equip_sound;
    bool restricted = false;
    Holders allowed;
    bool dispensable = false, swappable = false, wears_when_hurt = false, put_on_others = false, shorn_off = false;
    Sound shearing_sound;
};

Said said(const ItemStack& stack) {
    Said e;
    const Patches::Found f = patches().find(stack.patch(), component::kEquippable);
    if (f.state != Patches::State::kSet) return e;
    proto::Reader in(f.value);
    in.varint();  // (ItemStack::equip_slot)
    e.sets = true;
    e.equip_sound = read_sound(in);
    for (u32 i = 0; i < 2; ++i)  // assetId, cameraOverlay
        if (in.u8v()) in.str(~0u);
    e.allowed = read_optional_holders(in, "minecraft:entity_type", e.restricted);
    for (bool* const b : {&e.dispensable, &e.swappable, &e.wears_when_hurt, &e.put_on_others, &e.shorn_off}) *b = in.u8v() != 0;
    e.shearing_sound = read_sound(in);
    return e;
}

// What the patch says of one of them, or what the item's own row does (`flag`, of combat_row(stack).flags).
template <class Row>
bool one(const ItemStack& stack, bool Said::* which, Row row) {
    if (UNLIKELY(stack.has_patch()))
        if (const Said e = said(stack); e.sets) return e.*which;
    return row(combat_row(stack).flags);
}

}  // namespace

bool swappable(const ItemStack& stack) {
    return one(stack, &Said::swappable, [](u8 flags) { return !(flags & combat::kNotSwappable); });
}
bool wears_when_hurt(const ItemStack& stack) {
    return one(stack, &Said::wears_when_hurt, [](u8 flags) { return (flags & combat::kWearsWhenHurt) != 0; });
}
bool dispensable(const ItemStack& stack) {
    return one(stack, &Said::dispensable, [](u8) { return true; });  // (of every item: gen_mobs looks)
}
bool put_on_others(const ItemStack& stack) {
    return stack.equip_slot() != kNoEquipSlot &&
           one(stack, &Said::put_on_others, [](u8 flags) { return (flags & combat::kPutOnOthers) != 0; });
}
bool shorn_off(const ItemStack& stack) {
    return stack.equip_slot() != kNoEquipSlot &&
           one(stack, &Said::shorn_off, [](u8 flags) { return (flags & combat::kShornOff) != 0; });
}

Sound equip_sound(const ItemStack& stack) {
    if (UNLIKELY(stack.has_patch()))
        if (const Said e = said(stack); e.sets) return e.equip_sound;
    return Sound::of(stack.info().equip_sound);
}
Sound shearing_sound(const ItemStack& stack) {
    if (UNLIKELY(stack.has_patch()))
        if (const Said e = said(stack); e.sets) return e.shearing_sound;
    return Sound::of_row(combat_row(stack).shearing_sound);
}

std::optional<bool> patched_wearer(const ItemStack& stack, u32 type) {
    if (LIKELY(!stack.has_patch())) return {};
    const Said e = said(stack);
    if (!e.sets) return {};
    return !e.restricted || e.allowed.has(type);
}

bool ItemStack::players_may_wear() const {
    if (const std::optional<bool> says = patched_wearer(*this, proto::gen::entity_type::kPlayer)) return *says;
    return !(info().flags & world::item_flag::kEquipRestricted);
}

}  // namespace item
