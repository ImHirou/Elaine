// SPDX-License-Identifier: GPL-3.0-or-later
// What boats and carts have in common (VehicleEntity, 26.3): made, hit and broken - and what one holds behind a screen
// (ContainerEntity: a boat with a chest, a cart with a chest or a hopper). What a boat does and what a cart does: boats.cpp,
// minecarts.cpp. docs/conventions/riding.md.
#include "server/entities/vehicles.hpp"

#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/piglins.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

void Game::vehicle_made(u32 slot) {
    const u32 row = ents_.by_slot(slot), type = ents_.type[row];
    start_ticking(slot, gp::kEntity[type].mover);
    enter_push_grid(slot, ents_.x[row], ents_.z[row], entity_type::kInfo[type].width);
    if (entity::is_boat(type))
        boat_made(slot);
    else
        cart_made(slot);
}

void Game::vehicle_gone(u32 slot) {
    if (entity::is_boat(ents_.type[ents_.by_slot(slot)]))
        boat_gone(slot);
    else
        cart_gone(slot);
}

// ---------------------------------------------------------------------------- hit and broken

bool Game::hurt_vehicle(u32 row, const entity::DamageSource& source, float damage) {
    if (invulnerable_to_base(row, source)) return false;
    const i32 to_side = java_sub(0, ents_.hull(row).hurt_dir);
    const float taken = ents_.hull(row).damage + damage * 10.0f;
    ents_.set_hurt_dir(row, to_side);
    ents_.set_hurt_time(row, 10);
    mark_hurt(row);  // (...which wakes it: what a hit shows of it counts down)
    ents_.set_damage(row, taken);
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    game_event_of(events::kEntityDamage, row, by);
    const bool creative = by < players_.size() && players_[by].instabuild();
    if ((!creative && taken > 40.0f) || (entity::is_cart(ents_.type[row]) && cart_breaks_of(row, source)))
        destroy_vehicle(row, source);
    else if (creative)
        remove_entity(ents_.slot[row]);  // discard: nothing is left of it but what it held
    return true;
}

// destroy(level, source): "kill(level)", and then what it was made of, named as it was, where it stood (spawnAtLocation) - while
// the game rule entity_drops holds. (What it held falls out of it whatever the rule says: AbstractMinecartContainer.remove and
// AbstractChestBoat.remove do that, before chestVehicleDestroyed asks.)
void Game::destroy_vehicle(u32 row, const entity::DamageSource& source) {
    const u32 type = ents_.type[row];
    const bool holds = holds_.find(ents_.slot[row]) != nullptr;
    if (entity::is_cart(type) && cart_destroyed(row, source)) return;  // MinecartTNT.destroy
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    item::PatchBuilder named;
    if (const entity::Cold* cold = ents_.cold(row); cold && !cold->name.empty())
        named.set(item::component::kCustomName, cold->name);
    item::PatchId patch = 0;
    if (named.build(patch) != item::Verdict::kOk) patch = 0;
    remove_entity(ents_.slot[row]);
    if (!entity_drops_) return;
    if (const u32 item = vehicle_item(type); item != world::kNoId) spawn_item(ItemStack(item, 1, patch), x, y, z, 10);
    // ContainerEntity.chestVehicleDestroyed, behind the same rule: "if (source.getDirectEntity() instanceof Player player)
    // PiglinAi.angerNearbyPiglins(level, player, true)" - of a hopper's too.
    if (UNLIKELY(holds) && source.direct != entity::kNoEntity)
        if (const u32 by = ents_.by_slot(source.direct); by != kNone && by < players_.size())
            piglins::anger_nearby(*this, by, true);
}

// The item it was put down as, which has its entity's name - but of a cart with a command block or a spawner in it, the cart
// alone (MinecartCommandBlock, MinecartSpawner.getDropItem: "Items.MINECART").
u32 Game::vehicle_item(u32 type) {
    if (type == entity_type::kCommandBlockMinecart || type == entity_type::kSpawnerMinecart) type = entity_type::kMinecart;
    return world::find_item(entity_type::kNames[type]);
}

// ---------------------------------------------------------------------------- what one holds

Hold& Game::make_hold(u32 slot, u8 size) {
    Hold& h = holds_.make(slot);
    h.size = size;
    return h;
}

// unpackChestVehicleLootTable: by the seed it names, or without one by the world's sequence of the table, with ORIGIN where it
// stands ("this.position()") and, of a player, "withLuck(player.getLuck()).withParameter(THIS_ENTITY, player)". (A map in one leads
// nowhere: what a chest's leads to is searched for by its block - unpack_loot.)
void Game::unpack_hold(u32 slot, u32 pi) {
    Hold* const h = holds_.find(slot);
    if (!h || LIKELY(h->keep == kNone)) return;
    nbt::Doc doc;
    const nbt::Tag table = kept_entry(h->keep, "LootTable", doc);
    const std::string name = table ? nbt::to_utf8(table.str()) : std::string();
    const nbt::Tag seeded = table ? doc.root().get("LootTableSeed") : nbt::Tag{};
    const i64 seed = seeded.numeric() ? seeded.as_long() : 0;
    // "if (player != null) CriteriaTriggers.GENERATE_LOOT.trigger(player, getContainerLootTable())"
    if (pi != kNone && !name.empty()) Criteria::player_generates_container_loot(*this, pi, name);
    drop_kept(h->keep);  // setContainerLootTable(null)
    const u32 row = ents_.by_slot(slot);
    if (name.empty()) return;
    loot::Params given;
    given.at(ents_.x[row], ents_.y[row], ents_.z[row]);
    if (pi != kNone) given.self = pi, given.luck = luck_of(pi);
    fill_loot(name, seed, given, h->items, nullptr, nullptr, h->size);
}

// ServerPlayer.openMenu, of a ContainerEntity: a chest's three rows, or a hopper's five places, under the name the entity goes by
// (Entity.getDisplayName: with what a chat shows of it). createMenu: "if (getContainerLootTable() != null &&
// player.isSpectator()) return null" - who watches does not have it filled.
bool Game::open_hold(u32 pi, u32 row) {
    const u32 slot = ents_.slot[row];
    const Hold* const h = holds_.find(slot);
    if (!h) return false;
    if (h->keep != kNone && players_[pi].spectator()) {
        cannot_watch(pi);
        return true;
    }
    unpack_hold(slot, pi);
    base::ByteBuf title;
    display_name(row).encode(title);
    const bool hopper = h->size == 5;
    open_menu(pi, Menu::Kind::kChest, hopper ? gen::menu::kHopper : gen::menu::kGeneric9x3, {title.data, title.len},
              hopper ? 1 : 3, hopper ? 5 : 0);
    Player& p = players_[pi];
    p.open_counted = false;  // (it has no lid; stopOpen: hold_closed)
    p.open_entity = ents_.handle(row);
    send_menu(pi);
    // (gameEvent(CONTAINER_OPEN, player) and PiglinAi.angerNearbyPiglins are its caller's: of a spectator there are none.)
    return true;
}

// AbstractChestBoat.stopOpen, MinecartChest.stopOpen: "level().gameEvent(CONTAINER_CLOSE, position(),
// Context.of(containerUser.getLivingEntity()))". (A cart with a hopper has none.)
void Game::hold_closed(entity::Handle of, u32 pi) {
    const u32 row = ents_.resolve(of);
    if (row == kNone || !entity::is_hull(ents_.type[row]) || ents_.type[row] == entity_type::kHopperMinecart) return;
    game_event_of(events::kContainerClose, row, pi);
}

// ContainerEntity.setChanged is nothing. Who has it open is shown it every tick (sync_menus), a detector rail reads it when it
// looks, and a chunk that has entities is written whenever it is saved.
void Game::hold_changed(u32) {}

// Containers.dropContents(level, entity, container) - which asks for each stack, and so has the table rolled first.
void Game::drop_hold(u32 slot) {
    unpack_hold(slot);
    Hold* const h = holds_.find(slot);
    if (!h) return;
    const u32 row = ents_.by_slot(slot);
    drop_contents({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])}, h->items, h->size);
}

// It is gone, and what it held with it: whoever looks into it sees that one last time, and the screen closes (ServerPlayer.tick:
// broadcastChanges, then stillValid).
void Game::hold_gone(u32 slot) {
    Hold* const h = holds_.find(slot);
    if (!h) return;
    const entity::Handle it = ents_.handle(ents_.by_slot(slot));
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].open_entity != it) continue;
        tell_menu(pi);
        close_menu(pi, true);
    }
    drop_kept(h->keep);
    holds_.drop(slot);
}

// readChestVehicleSaveData: a loot table, or else the stacks. (A stack this server does not read is left out, as one that is
// wrong is.)
void Game::read_hold_tag(nbt::Tag tag, u8 size, HoldTag& out) {
    proto::Identifier id;
    std::string name;
    if (const nbt::Tag table = tag.get("LootTable");
        table.type == nbt::kString && proto::parse_identifier(name = nbt::to_utf8(table.str()), id)) {
        base::ByteBuf raw;
        nbt::Writer w(raw);
        w.root(nbt::kCompound);
        w.put_string("LootTable", std::string(id.ns) + ":" + std::string(id.path));
        if (const nbt::Tag seed = tag.get("LootTableSeed"); seed.numeric() && seed.as_long() != 0)
            w.put_long("LootTableSeed", seed.as_long());
        w.end_compound();
        out.loot.assign(raw.data, raw.data + raw.len);
        return;
    }
    const nbt::Tag items = tag.get("Items");
    if (items.type != nbt::kList) return;
    for (const nbt::Tag e : items.elements()) {
        if (e.type != nbt::kCompound) continue;
        const nbt::Tag slot = e.get("Slot");  // (ExtraCodecs.UNSIGNED_BYTE, as a chest's)
        const u8 at = slot.numeric() ? static_cast<u8>(slot.as_int()) : u8{0};
        ItemStack stack;
        if (item::stack_from_nbt(e, stack, true) == item::Verdict::kOk && at < size) out.items.emplace_back(at, std::move(stack));
    }
}

void Game::take_hold_tag(u32 slot, HoldTag&& tag) {
    Hold* const h = holds_.find(slot);
    if (!h) return;
    for (ItemStack& stack : h->items) stack = {};  // clearItemStacks
    drop_kept(h->keep);
    if (!tag.loot.empty()) h->keep = keep_tag(tag.loot);
    for (auto& [at, stack] : tag.items)
        if (at < h->size) h->items[at] = std::move(stack);
}

// addChestVehicleSaveData
void Game::write_hold_tag(u32 slot, nbt::Writer& w) const {
    const Hold* const h = holds_.find(slot);
    if (!h) return;
    if (h->keep != kNone) {
        nbt::Doc doc;
        for (const std::string_view name : {"LootTable", "LootTableSeed"})
            if (const nbt::Tag e = kept_entry(h->keep, name, doc)) w.put_raw(name, e.type, e.bytes());
        return;
    }
    u32 held = 0;
    for (u32 i = 0; i < h->size; ++i) held += !h->items[i].empty();
    w.begin_list("Items", held ? nbt::kCompound : nbt::kEnd, held);  // ContainerHelper.saveAllItems
    for (u32 i = 0; i < h->size; ++i) {
        if (h->items[i].empty()) continue;
        w.put_byte("Slot", static_cast<i8>(i));
        item::stack_to_nbt(h->items[i], w);
        w.end_compound();
    }
}

}  // namespace server
