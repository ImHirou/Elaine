// SPDX-License-Identifier: GPL-3.0-or-later
// The beacon: over a pyramid of iron, gold, emerald, diamond or netherite, with nothing that stops light over it, it
// gives the players around it the effect it was paid to give.
//
// From the 26.3 jar, each function names the method it follows: BeaconBlock (useWithoutItem), BeaconBlockEntity (tick,
// updateBase, validateEffects, getRequiredLevelsFor, applyEffects, playSound, setRemoved, loadAdditional,
// saveAdditional, getUpdateTag, createMenu, its ContainerData), BeaconMenu (updateEffects, encodeEffect, decodeEffect),
// ServerGamePacketListenerImpl.handleSetBeaconPacket.
//
// Its beam is looked for ten blocks a tick, from the beacon up to the top of its column (the WORLD_SURFACE
// heightmap): a beacon or stained glass carries it on, what lets light through (or bedrock) lengthens it, anything
// else ends it - and when the look is over the beam is what it found. What the server keeps of it is whether there
// is one (Beacon::beam) and whether the look under way has found one so far (Beacon::checking): the colours are the
// client's, which looks for itself. Every eightieth tick of the game a beacon with a beam counts its levels
// (updateBase) and gives what it was paid for; a look that ends with levels where there were none is heard to
// activate, the other way round to deactivate.
//
// Its menu is a BeaconMenu: one slot, the payment, which is the menu's own (thrown out when it closes) - and the
// beacon's three numbers (levels, primary, secondary: Beacon::data). Its screen sends the two effects it chose
// (set_beacon); they are taken where something was paid and the levels allow them, and the payment is used up.
//
// What is NOT here: the beam's colours (the client's).
#include "base/log.hpp"
#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace fx = proto::gen::effect;

namespace {

constexpr i32 kMaxLevels = 4;            // MAX_LEVELS
constexpr i32 kBlocksCheckPerTick = 10;  // BLOCKS_CHECK_PER_TICK
// BEACON_EFFECTS: what each level gives.
constexpr u32 kEffects[kMaxLevels][2] = {
    {fx::kSpeed, fx::kHaste}, {fx::kResistance, fx::kJumpBoost}, {fx::kStrength, ~0u}, {fx::kRegeneration, ~0u}};

bool tagged(std::span<const unsigned short> tag, BlockState s) {
    const u32 block = world::block_of(s);
    for (const unsigned short b : tag)
        if (b == block) return true;
    return false;
}

// getRequiredLevelsFor, of an effect as BeaconMenu.encodeEffect has it (0: none).
i32 required_levels(i32 encoded) {
    if (encoded == 0) return 0;
    for (i32 level = 0; level < kMaxLevels; ++level)
        for (const u32 effect : kEffects[level])
            if (effect != ~0u && static_cast<i32>(effect) + 1 == encoded) return level + 1;
    return INT32_MAX;
}
// A text component that is kept as an entry of a tag, as a tag of its own (type, payload).
std::span<const u8> nameless(nbt::Tag entry, base::ByteBuf& scratch) {
    scratch.clear();
    *scratch.reserve(1) = entry.type;
    ++scratch.len;
    scratch.append(entry.bytes().data(), entry.bytes().size());
    return {scratch.data, scratch.len};
}

// filterEffect: an effect a beacon gives, or none.
i32 filtered(i32 encoded) { return required_levels(encoded) <= kMaxLevels ? encoded : 0; }

// validateEffects
bool valid(i32 primary, i32 secondary, i32 levels) {
    if (secondary != 0 && levels < kMaxLevels) return false;
    const i32 p = required_levels(primary), s = required_levels(secondary);
    if (p > levels || s > levels) return false;
    if (p >= kMaxLevels) return false;
    return s == 0 || s >= kMaxLevels || primary == secondary;
}

}  // namespace

bool Game::beacon_gives(u32 effect) { return required_levels(static_cast<i32>(effect) + 1) <= kMaxLevels; }

Beacon* Game::beacon_of(u32 gadget) {
    for (Beacon& b : beacons_)
        if (b.gadget == gadget) return &b;
    return nullptr;
}

// The BeaconBlockEntity constructor and setLevel: no levels, no beam, no look under way.
void Game::new_beacon(u32 gadget) {
    Beacon b;
    b.gadget = gadget;
    b.last_check_y = world_.min_y() - 1;
    beacons_.push_back(b);
}

// BeaconBlockEntity.setRemoved: heard to deactivate, whatever it did.
void Game::beacon_freed(u32 gadget) {
    const Gadget& g = gadgets_[gadget];
    play_sound(gen::sound::kBlockBeaconDeactivate, cb::Sound::kSourceBlocks, g.x + 0.5, g.y + 0.5, g.z + 0.5, 1.0f, 1.0f);
    for (Beacon& b : beacons_)
        if (b.gadget == gadget) b.gadget = kNone;  // (tick_beacons takes the entry out)
    // Whoever has its screen open: in vanilla the menu finds its block gone at its player's next tick (stillValid)
    // and closes. Here it closes now, as a chest's does (close_menus_on) - a menu left open would show the numbers
    // of a beacon that is no more (Containers::numbers), or of the next one to get this gadget.
    for (u32 pi = 0; pi < players_.size(); ++pi)
        if (players_[pi].menu.kind() == Menu::Kind::kBeacon && players_[pi].open_data[0] == gadget) close_menu(pi, true);
}

// What it saves of its own (saveAdditional): its effects - by name, of those that are a beacon's - its levels, its
// name and its lock.
void Game::write_beacon(u32 gadget, nbt::Writer& w) {
    const Gadget& g = gadgets_[gadget];
    nbt::Doc doc;
    const nbt::Tag kept = g.keep != kNone && doc.parse(opaque_[g.keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone
                              ? doc.root()
                              : nbt::Tag{};
    for (const std::string_view name : {"primary_effect", "secondary_effect"})
        if (const nbt::Tag e = kept.get(name)) w.put_raw(name, e.type, e.bytes());
    const Beacon* b = beacon_of(gadget);
    w.put_int("Levels", b ? b->data[0] : 0);
    for (const std::string_view name : {"CustomName", "lock"})
        if (const nbt::Tag e = kept.get(name)) w.put_raw(name, e.type, e.bytes());
}

// BeaconBlockEntity.getUpdateTag (saveCustomOnly) - what its chunk's packet carries - and the menu's numbers of its
// effects, as its kept tag names them.
void Game::show_beacon(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    Beacon* b = beacon_of(ref->data);
    if (b) {
        nbt::Doc doc;
        for (u32 i = 0; i < 2; ++i) {
            const nbt::Tag e = kept_entry(gadgets_[ref->data].keep, i ? "secondary_effect" : "primary_effect", doc);
            const u32 effect = e.type == nbt::kString ? find_effect(e.str()) : fx::kCount;
            b->data[1 + i] = effect < fx::kCount ? filtered(static_cast<i32>(effect) + 1) : 0;
        }
    }
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    write_beacon(ref->data, w);
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// Its effects are these (the menu's numbers): into its kept tag, by name, before its name and its lock.
void Game::store_beacon_effects(u32 gadget) {
    Gadget& g = gadgets_[gadget];
    const Beacon* b = beacon_of(gadget);
    if (!b) return;
    nbt::Doc doc;
    const nbt::Tag kept = g.keep != kNone && doc.parse(opaque_[g.keep], nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone
                              ? doc.root()
                              : nbt::Tag{};
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    u32 entries = 0;
    for (u32 i = 0; i < 2; ++i) {
        if (b->data[1 + i] == 0) continue;
        w.put_string(i ? "secondary_effect" : "primary_effect", fx::kInfo[b->data[1 + i] - 1].name);
        ++entries;
    }
    if (kept)
        for (const nbt::Tag e : kept.entries()) {
            if (e.name() == "primary_effect" || e.name() == "secondary_effect") continue;
            w.put_raw(e.name(), e.type, e.bytes());
            ++entries;
        }
    w.end_compound();
    drop_kept(g.keep);
    if (entries) g.keep = keep_tag({tag.data, tag.len});
    show_beacon({g.x, g.y, g.z});
    world_.mark_dirty(g.x, g.z);
}

// BlockEntity.applyComponents, of a beacon: its name and its lock are the stack's - or none, where the stack has none
// (applyImplicitComponents) - and the rest of the stack's patch are its components. (Its effects stay.)
void Game::beacon_from_stack(BlockPos pos, const ItemStack& stack) {
    namespace comp = item::component;
    using State = item::Patches::State;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    Gadget& g = gadgets_[ref->data];
    nbt::Doc kept;
    base::ByteBuf rest, map;
    nbt::Writer w(rest), mw(map);
    w.root(nbt::kCompound);
    u32 entries = 0, components = 0;
    for (const std::string_view name : {"primary_effect", "secondary_effect"})
        if (const nbt::Tag e = kept_entry(g.keep, name, kept)) w.put_raw(name, e.type, e.bytes()), ++entries;
    if (const item::Patches::Found name = item::effective(stack, comp::kCustomName); name.state == State::kSet) {
        w.put_raw("CustomName", static_cast<nbt::Type>(name.value[0]), name.value.subspan(1));
        ++entries;
    }
    if (const item::Patches::Found lock = item::effective(stack, comp::kLock); lock.state == State::kSet) {
        w.put_raw("lock", static_cast<nbt::Type>(lock.value[0]), lock.value.subspan(1));
        ++entries;
    }
    if (stack.patch()) {
        for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
            const bool taken = e.type == comp::kBlockEntityData || e.type == comp::kBlockState || e.type == comp::kCustomName ||
                               e.type == comp::kLock;
            if (e.removed || taken || item::transient(e.type)) continue;
            item::value_to_nbt(e.type, item::patches().wire(stack.patch()).subspan(e.off, e.len), mw,
                               item::component_name(e.type));
            ++components;
        }
    }
    if (components) {
        mw.end_compound();
        w.put_raw("components", nbt::kCompound, {map.data, map.len});
    }
    w.end_compound();
    drop_kept(g.keep);
    if (entries + components) g.keep = keep_tag({rest.data, rest.len});
    show_beacon(pos);
    world_.mark_dirty(pos.x, pos.z);
}

// BeaconBlockEntity.updateBase: how many layers of the pyramid under it are whole - four at the most.
i32 Game::beacon_levels(BlockPos pos) const {
    i32 levels = 0;
    for (i32 step = 1; step <= kMaxLevels; ++step) {
        const i32 y = pos.y - step;
        if (y < world_.min_y()) break;
        for (i32 x = pos.x - step; x <= pos.x + step; ++x)
            for (i32 z = pos.z - step; z <= pos.z + step; ++z)
                if (!world::is(world_.block(x, y, z), gen::beacon::kBase)) return levels;
        levels = step;
    }
    return levels;
}

// BeaconBlockEntity.applyEffects: the players within ten blocks for every level and ten more - and anywhere above -
// are given its primary effect, the stronger where four levels give it twice; with four levels, the secondary too.
// For nine seconds and two a level, ambient. (getEntitiesOfClass(Player): no spectators.)
void Game::beacon_effects(BlockPos pos, const Beacon& b) {
    const i32 levels = b.data[0], primary = b.data[1], secondary = b.data[2];
    if (primary == 0) return;
    const double range = static_cast<double>(levels * 10 + 10);
    const u8 amplifier = levels >= kMaxLevels && primary == secondary ? 1 : 0;
    const i32 duration = (9 + levels * 2) * 20;
    // "new AABB(pos).inflate(range).expandTowards(0, level.getHeight(), 0)"
    const world::Aabb area{
        {pos.x - range, pos.y - range, pos.z - range},
        {pos.x + 1 + range, pos.y + 1 + range + static_cast<double>(world_.max_y() + 1 - world_.min_y()), pos.z + 1 + range}};
    constexpr u8 kFlags = entity::Effect::kAmbient | entity::Effect::kVisible | entity::Effect::kShowIcon;
    const u32 np = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < np; ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        const PoseSize size = pose_size(ents_.pose[pi]);
        if (!world::intersects(world::entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], size.width, size.height), area)) continue;
        add_effect(pi, {static_cast<i32>(duration), static_cast<u8>(primary - 1), amplifier, kFlags});
        if (levels >= kMaxLevels && primary != secondary && secondary != 0)
            add_effect(pi, {static_cast<i32>(duration), static_cast<u8>(secondary - 1), 0, kFlags});
    }
}

// BeaconBlockEntity.tick for every beacon, where vanilla ticks block entities: after the entities.
void Game::tick_beacons() {
    const u64 now = time_;
    for (usize i = 0; i < beacons_.size(); ++i) {
        if (beacons_[i].gadget == kNone) {
            beacons_[i] = beacons_.back();
            beacons_.pop_back();
            --i;
            continue;
        }
        Beacon& b = beacons_[i];
        const Gadget& g = gadgets_[b.gadget];
        const BlockPos pos{g.x, g.y, g.z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking || !in_border(pos))) continue;  // Level.shouldTickBlocksAt
        // The look for its beam: from itself, ten blocks a tick, up to the top of its column.
        i32 check_y;
        if (b.last_check_y < pos.y) {
            check_y = pos.y;
            b.checking = false;
            b.last_check_y = pos.y - 1;
        } else {
            check_y = b.last_check_y + 1;
        }
        const i32 top =
            static_cast<i32>(chunk->world_surface.get(static_cast<u32>((pos.x & 15) + (pos.z & 15) * 16))) + world_.min_y();
        for (i32 n = 0; n < kBlocksCheckPerTick && check_y <= top; ++n) {
            const BlockState s = world_.block(pos.x, check_y, pos.z);
            if (tagged(gen::beacon::kBeam, s)) {
                b.checking = true;  // (a section of its colour, or one more block of the last)
            } else if (!b.checking || (world::dampening(s) >= 15 &&
                                       world::block_of(s) != world::block_of(static_cast<BlockState>(gen::block::kBedrock)))) {
                b.checking = false;  // ("checkingBeamSections.clear()": the look is over)
                b.last_check_y = top;
                break;
            }
            ++check_y;
            ++b.last_check_y;
        }
        const i32 previous = b.data[0];
        if (now % 80 == 0) {
            if (b.beam) b.data[0] = beacon_levels(pos);
            if (b.data[0] > 0 && b.beam) {
                beacon_effects(pos, b);
                play_sound(gen::sound::kBlockBeaconAmbient, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f,
                           1.0f);
            }
            if (b.data[0] != previous) show_beacon(pos);  // (what a chunk sent after this says: Levels)
        }
        if (b.last_check_y >= top) {  // the look is over: its beam is what it found
            b.last_check_y = world_.min_y() - 1;
            const bool was = previous > 0, is = b.data[0] > 0;
            b.beam = b.checking;
            if (!was && is) {
                play_sound(gen::sound::kBlockBeaconActivate, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                           1.0f, 1.0f);
                // "new AABB(x, y, z, x, y - 4, z).inflate(10.0, 5.0, 10.0)", of the numbers of its block
                const double x = pos.x, y = pos.y, z = pos.z;
                players_in({{x - 10.0, y - 4.0 - 5.0, z - 10.0}, {x + 10.0, y + 5.0, z + 10.0}},
                           [&, levels = b.data[0]](u32 pi) { Criteria::construct_beacon(*this, pi, levels); });
            } else if (was && !is)
                play_sound(gen::sound::kBlockBeaconDeactivate, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                           1.0f, 1.0f);
        }
    }
}

// BeaconBlock.useWithoutItem -> openMenu: its menu - not for who holds the wrong key to its lock.
Game::Used Game::use_beacon(u32 pi, BlockPos pos, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    Player& p = players_[pi];
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !beacon_of(ref->data)) return Used::kSuccess;
    const u32 gadget = ref->data;
    nbt::Doc kept;
    base::ByteBuf named;
    const nbt::Tag name = kept_entry(gadgets_[gadget].keep, "CustomName", kept);
    const std::span<const u8> title = name ? nameless(name, named) : std::span<const u8>(title_beacon_);
    // BeaconBlockEntity.createMenu: "lockKey.canUnlock(player)", or the rattle and no menu
    if (!p.spectator() && !unlocks(gadgets_[gadget].keep, p.menu.inv.selected_item())) {
        chest_locked(pi, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                     name ? text::Text::encoded(title) : text::Text::translatable("container.beacon"));
        award_stat(pi, stat::gen::kInteractWithBeacon);
        return Used::kSuccess;
    }
    open_menu(pi, Menu::Kind::kBeacon, gen::menu::kBeacon, title, 0);
    p.open_pos = pos;
    p.open_data[0] = gadget;
    send_menu(pi);
    if (!p.spectator()) award_stat(pi, stat::gen::kInteractWithBeacon);
    return Used::kSuccess;
}

// ServerGamePacketListenerImpl.handleSetBeaconPacket -> BeaconMenu.updateEffects: what was paid with is used up
// for the two effects - where both are the beacon's to give at its levels. One that cannot be is no client's that
// is vanilla's: it is sent away.
void Game::on_set_beacon(u32 pi, const sb::SetBeacon& s) {
    if ((s.has_primary && s.primary >= fx::kCount) || (s.has_secondary && s.secondary >= fx::kCount))  // (no holder: no decode)
        return kick_malformed(pi, proto::ids::play::sb::kSetBeacon);
    Player& p = players_[pi];
    if (p.menu.kind() != Menu::Kind::kBeacon || !menu_still_valid(pi)) return;
    Beacon* b = beacon_of(p.open_data[0]);
    if (!b) return;
    const i32 primary = s.has_primary ? static_cast<i32>(s.primary) + 1 : 0;
    const i32 secondary = s.has_secondary ? static_cast<i32>(s.secondary) + 1 : 0;
    if (p.menu.payment().empty() || !valid(primary, secondary, b->data[0])) {
        LOG_WARN("Player %s tried to set invalid beacon effects", p.name.c_str());
        return kick(pi, text::Text::translatable("multiplayer.disconnect.generic"));
    }
    // ContainerData.set(DATA_PRIMARY): heard where it has a beam.
    if (b->beam) {
        const Gadget& g = gadgets_[b->gadget];
        play_sound(gen::sound::kBlockBeaconPowerSelect, cb::Sound::kSourceBlocks, g.x + 0.5, g.y + 0.5, g.z + 0.5, 1.0f, 1.0f);
    }
    b->data[1] = filtered(primary);
    b->data[2] = filtered(secondary);
    p.menu.payment().shrink(1);  // paymentSlot.remove(1)
    if (p.menu.payment().empty()) p.menu.payment() = {};
    store_beacon_effects(b->gadget);  // ("access.execute(Level::blockEntityChanged)")
}

}  // namespace server
