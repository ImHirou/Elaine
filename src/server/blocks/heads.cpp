// SPDX-License-Identifier: GPL-3.0-or-later
// Heads and banners: blocks whose block entity is what their item was.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   AbstractSkullBlock (getStateForPlacement, neighborChanged), SkullBlock, WallSkullBlock, SkullBlockEntity
//   AbstractBannerBlock (getCloneItemStack), BannerBlock, WallBannerBlock (canSurvive, updateShape,
//   getStateForPlacement), BannerBlockEntity
//   StandingAndWallBlockItem.getPlacementState, BlockEntity (applyComponents, collectComponents, getUpdateTag)
//   NoteBlock.getCustomSoundId, CopyComponentsFunction
//
// A head keeps whose it is (`profile`), what it sounds like on a note block (`note_block_sound`) and its name
// (`custom_name`); a banner its `patterns` and its name (`CustomName`). Nothing here acts on any of them but
// the note block: they are kept as the tags vanilla would save - entries of the tag a Gadget keeps beside its
// components (Game::opaque_) - shown to clients (a head's update tag is those entries, a banner's those and its
// components), given back to the item the block drops as, and read from a tag by the item components' own codecs
// (server/save/saved_tags.cpp).
//
// What is NOT here:
//   * a head's profile is not looked up (26.x: neither does a vanilla server - the client resolves it);
//   * a dragon's and a piglin's head move by the client's own count of ticks while `powered`;
//   * a banner on a map (MapItem.useOn: server/items/maps.cpp), on a shield or copied at a crafting table, the loom.
#include "item/codec.hpp"
#include "nbt/nbt.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace block_flag = world::block_flag;
namespace props = proto::gen::props;
namespace comp = item::component;

namespace {

// saveAdditional of the two block entities, in its order: an entry's name, and the item component it is
// (applyImplicitComponents / collectImplicitComponents) - whose codec is the entry's.
constexpr DecorEntry kHeadEntries[] = {
    {"profile", comp::kProfile}, {"note_block_sound", comp::kNoteBlockSound}, {"custom_name", comp::kCustomName}};
constexpr DecorEntry kBannerEntries[] = {{"patterns", comp::kBannerPatterns}, {"CustomName", comp::kCustomName}};

// BannerPatternLayers.EMPTY as a patch holds it: a list of none.
bool no_patterns(std::span<const u8> value) { return value.size() == 1 && value[0] == 0; }

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

u32 wall_facing(BlockState state, const BlockInfo& info, u32 stride) {
    return world::kNorth + (state - info.first_state) / stride;
}

}  // namespace

std::span<const DecorEntry> decor_entries(bool banner) {
    if (banner) return kBannerEntries;
    return kHeadEntries;
}

void Game::write_decor_entries(u32 kind, u32 keep, nbt::Writer& w) const {
    nbt::Doc doc;
    if (keep == kNone || doc.parse(opaque_[keep], nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    for (const DecorEntry& e : decor_entries(banner_kind(kind)))
        if (const nbt::Tag t = doc.root().get(e.name)) w.put_raw(e.name, t.type, t.bytes());
}

// BlockEntity.getUpdateTag: of a head what it saves of its own (saveCustomOnly), of a banner that and its
// components (saveWithoutMetadata) - which lies with the chunk, for its packet and for a block's update.
void Game::show_decor(BlockPos pos) {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    if (!shown_gadget(kind)) return;
    if (kind == block_kind::kBrushable) return show_brushable(pos);         // server/blocks/brushing.cpp
    if (game_master_kind(kind)) return show_game_master(pos);               // server/blocks/game_master.cpp
    if (kind == block_kind::kBeacon) return show_beacon(pos);               // server/blocks/beacons.cpp
    if (kind == block_kind::kVault) return show_vault(pos);                 // server/blocks/vaults.cpp
    if (kind == block_kind::kSpawner) return show_spawner(pos);             // server/blocks/spawners.cpp
    if (kind == block_kind::kTrialSpawner) return show_trial_spawner(pos);  // server/blocks/trial_spawners.cpp
    if (kind == block_kind::kEndGateway) return show_gateway(pos);          // server/blocks/portal_blocks.cpp
    if (kind == block_kind::kCreakingHeart) return show_heart(pos);         // server/blocks/creaking_hearts.cpp
    const u32 keep = gadgets_[ref->data].keep;
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    // (CopperGolemStatueBlockEntity has a getUpdatePacket and no getUpdateTag of its own: an empty tag, sent with
    // every change of its block.)
    if (decor_kind(kind)) write_decor_entries(kind, keep, w);
    if (banner_kind(kind)) {
        nbt::Doc doc;
        if (const nbt::Tag components = kept_entry(keep, "components", doc)) {
            w.put_raw("components", components.type, components.bytes());
        } else {
            w.begin_compound("components");
            w.end_compound();
        }
    }
    w.end_compound();
    world_.set_block_entity_tag(pos.x, pos.y, pos.z, {tag.data, tag.len});
}

// BlockEntity.setChanged and Level.sendBlockUpdated: it is saved again, and those who see it are told.
void Game::decor_changed(BlockPos pos) {
    show_decor(pos);
    world_.block_changed(pos.x, pos.y, pos.z);
    world_.mark_dirty(pos.x, pos.z);
}

// BlockEntity.applyComponents, of a head or a banner: what it takes for itself is the stack's - or nothing,
// where the stack has none (applyImplicitComponents) - and the rest of the stack's patch are its components.
void Game::decor_from_stack(BlockPos pos, const ItemStack& stack) {
    using State = item::Patches::State;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    const std::span<const DecorEntry> own = decor_kind(kind) ? decor_entries(banner_kind(kind)) : std::span<const DecorEntry>{};
    base::ByteBuf rest, map;
    nbt::Writer w(rest), mw(map);
    w.root(nbt::kCompound);
    u32 entries = 0, components = 0;
    for (const DecorEntry& e : own) {
        const item::Patches::Found found = item::effective(stack, e.component);
        // ("if (!patterns.equals(BannerPatternLayers.EMPTY))": a banner of no patterns saves none)
        if (found.state != State::kSet || (e.component == comp::kBannerPatterns && no_patterns(found.value))) continue;
        item::value_to_nbt(e.component, found.value, w, e.name);
        ++entries;
    }
    if (stack.patch()) {
        for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
            bool taken = e.type == comp::kBlockEntityData || e.type == comp::kBlockState;
            for (const DecorEntry& mine : own) taken = taken || e.type == mine.component;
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
    Gadget& g = gadgets_[ref->data];
    drop_kept(g.keep);
    if (entries + components) g.keep = keep_tag({rest.data, rest.len});
    decor_changed(pos);
}

// BlockEntity.collectComponents, one of them: what the block entity at `pos` has of the component `type` -
// of what its class gives for itself (collectImplicitComponents: a container's name, a head's and a banner's
// own), else of the components it keeps.
bool Game::block_entity_component(BlockPos pos, u32 type, base::ByteBuf& out) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return false;
    const u32 kind = world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind;
    // (A campfire, a chiseled bookshelf, a shelf and a pot have CONTAINER of themselves; an ender chest, a jukebox and a lectern
    // have not.)
    const bool container = (chest_kind(kind) && kind != block_kind::kEnderChest && kind != block_kind::kJukebox &&
                            kind != block_kind::kLectern) ||
                           kind == block_kind::kFurnace;
    const u32 keep = kept_of(*ref, kind);
    nbt::Doc doc;
    const auto read = [&](nbt::Tag t) { return t && item::value_from_nbt(type, t, out) == item::Verdict::kOk; };
    if (decor_kind(kind)) {
        for (const DecorEntry& e : decor_entries(banner_kind(kind))) {
            if (e.component != type) continue;
            if (const nbt::Tag t = kept_entry(keep, e.name, doc)) return read(t);
            if (type != comp::kBannerPatterns) return false;
            *out.reserve(1) = 0;  // ("components.set(BANNER_PATTERNS, this.patterns)": a list of none is one all the same)
            ++out.len;
            return true;
        }
    }
    // SignBlockEntity.collectImplicitComponents: "if (this.isWaxed) components.set(WAXED, Unit.INSTANCE)"
    if (sign_kind(kind)) {
        const Sign& sign = signs_[ref->data];
        if (type == comp::kWaxed && sign.waxed) return true;  // (Unit: no bytes)
        if (type == comp::kSignTextFront || type == comp::kSignTextBack) {
            const std::span<const u8> text = sign_side(sign, type == comp::kSignTextBack);
            out.append(text.data(), text.size());
            return true;
        }
    }
    // CommandBlockEntity.collectImplicitComponents: its name
    if (kind == block_kind::kCommandBlock && type == comp::kCustomName) {
        const CommandBlockState* const c = const_cast<Game*>(this)->command_block_of(ref->data);
        if (!c || c->custom_name.empty()) return false;
        out.append(c->custom_name.data(), c->custom_name.size());
        return true;
    }
    // BeehiveBlockEntity.collectImplicitComponents: its bees (server/blocks/hives.cpp).
    if (kind == block_kind::kBeehive && type == comp::kBees) return hive_bees_component(pos, out);
    // DecoratedPotBlockEntity.collectImplicitComponents: its sherds (and what it holds, below).
    if (kind == block_kind::kDecoratedPot && type == comp::kPotDecorations) {
        if (const nbt::Tag sherds = kept_entry(keep, "sherds", doc)) return read(sherds);
        constexpr u8 kNoSides[4] = {0, 0, 0, 0};  // PotDecorations.EMPTY - which is not what the item has, that is four bricks
        out.append(kNoSides, sizeof kNoSides);
        return true;
    }
    // (BeaconBlockEntity's and EnchantingTableBlockEntity's: its name)
    if ((base_container(kind) || kind == block_kind::kBeacon || kind == block_kind::kEnchantingTable) && type == comp::kCustomName)
        return read(kept_entry(keep, "CustomName", doc));
    if (kind == block_kind::kBeacon && type == comp::kLock) return read(kept_entry(keep, "lock", doc));
    // BaseContainerBlockEntity.collectImplicitComponents besides: its lock, if it has one ("lockKey.equals(NO_LOCK)":
    // none), and what it holds - ItemContainerContents.fromItems: up to the last stack that is one, the slots
    // before it as they are, and a container of nothing all the same.
    if (base_container(kind) && type == comp::kLock) return read(kept_entry(keep, "lock", doc));
    if (container && type == comp::kContainer) {
        const ItemStack* items = chest_kind(kind) ? chests_[ref->data].items : furnaces_[ref->data].items;
        u32 slots = chest_kind(kind) ? container_size(kind) : Furnace::kSlots;
        while (slots > 0 && items[slots - 1].empty()) --slots;
        u32 held = 0;
        for (u32 i = 0; i < slots; ++i) held += !items[i].empty();
        base::ByteBuf raw;
        nbt::Writer w(raw);
        w.root(nbt::kList);
        w.begin_list(held ? nbt::kCompound : nbt::kEnd, held);
        for (u32 i = 0; i < slots; ++i) {
            if (items[i].empty()) continue;
            w.begin_compound();
            w.put_int("slot", static_cast<i32>(i));
            w.begin_compound("item");
            item::stack_to_nbt(items[i], w);
            w.end_compound();
            w.end_compound();
        }
        nbt::Doc list;
        return list.parse({raw.data, raw.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && read(list.root());
    }
    // RandomizableContainerBlockEntity.collectImplicitComponents: the table it is still to be filled from.
    if (chest_kind(kind) && type == comp::kContainerLoot) {
        const nbt::Tag table = kept_entry(keep, "LootTable", doc);
        if (table.type != nbt::kString) return false;
        const nbt::Tag seed = doc.root().get("LootTableSeed");
        base::ByteBuf raw;
        nbt::Writer w(raw);
        w.root(nbt::kCompound);
        w.put_raw("loot_table", table.type, table.bytes());
        if (seed.numeric() && seed.as_long() != 0) w.put_long("seed", seed.as_long());
        w.end_compound();
        nbt::Doc loot;
        return loot.parse({raw.data, raw.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && read(loot.root());
    }
    const nbt::Tag components = kept_entry(keep, "components", doc);
    return components.type == nbt::kCompound && read(components.get(item::component_name(type)));
}

// CopyComponentsFunction, from a block entity: each of the components named that it has, onto the stack.
void Game::copy_block_entity_components(ItemStack& stack, BlockPos pos, std::span<const u16> types) {
    item::PatchBuilder patch(stack.patch());
    bool any = false;
    base::ByteBuf value;
    for (const u16 type : types) {
        value.clear();
        if (!block_entity_component(pos, type, value)) continue;
        patch.set(type, {value.data, value.len});
        any = true;
    }
    item::PatchId id = 0;
    if (any && patch.build(id) == item::Verdict::kOk)
        stack = ItemStack(stack.item(), stack.count(), item::sanitized(stack.item(), id));
}

// AbstractBannerBlock.getCloneItemStack: BannerBlockEntity.getItem - the banner with all its block entity has.
ItemStack Game::banner_item(BlockPos pos) {
    ItemStack stack(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).item, 1);
    std::vector<u16> types = {static_cast<u16>(comp::kBannerPatterns), static_cast<u16>(comp::kCustomName)};
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    nbt::Doc doc;
    if (ref && !(ref->data & kOpaqueBlockEntity))
        if (const nbt::Tag components = kept_entry(gadgets_[ref->data].keep, "components", doc);
            components.type == nbt::kCompound)
            for (const nbt::Tag e : components.entries())
                if (const u32 type = item::find_component(nbt::to_utf8(e.name())); type != item::kNoComponent)
                    types.push_back(static_cast<u16>(type));
    copy_block_entity_components(stack, pos, types);
    return stack;
}

// ---------------------------------------------------------------------------- placing, staying

// StandingAndWallBlockItem.getPlacementState over the two blocks of a head or of a banner: looking down first it
// stands, else it is the wall block - never from above (attachmentDirection DOWN).
BlockState Game::decor_for_placement(u32 pi, const sb::UseItemOn& u, const BlockInfo& block, u32 kind, BlockPos at,
                                     bool replacing_clicked) const {
    const auto none = world::Section::kNoState;
    const float yaw = ents_.yaw[pi];
    u32 dirs[6];
    placement_directions(pi, u.direction, replacing_clicked, dirs);
    BlockState standing, wall = none;
    if (kind == block_flag::kPlaceHead) {
        // AbstractSkullBlock.getStateForPlacement: powered under a signal. SkullBlock: turned as its placer looks.
        // WallSkullBlock: against the first block beside it, of those its placer looks at, that does not give way.
        const u32 unpowered = has_neighbour_signal(at) ? 0 : 1;
        standing = static_cast<BlockState>(block.alt[0] + unpowered * props::skull::kPoweredStride +
                                           rotation_segment(yaw) * props::skull::kRotationStride);
        for (const u32 dir : dirs) {
            if (dir < world::kNorth || gives_way(state_for_client(step(at, dir)))) continue;
            wall =
                static_cast<BlockState>(block.alt[1] + (world::opposite(dir) - world::kNorth) * props::wall_skull::kFacingStride +
                                        unpowered * props::wall_skull::kPoweredStride);
            break;
        }
    } else {
        // BannerBlock: turned to its placer. WallBannerBlock: on the first wall its placer looks at that holds it.
        standing = static_cast<BlockState>(block.alt[0] + rotation_segment(yaw + 180.0f) * props::banner::kRotationStride);
        for (const u32 dir : dirs) {
            if (dir < world::kNorth) continue;
            const BlockState s =
                static_cast<BlockState>(block.alt[1] + (world::opposite(dir) - world::kNorth) * props::horizontal::kFacingStride);
            if (!can_survive(s, at)) continue;
            wall = s;
            break;
        }
    }
    for (const u32 dir : dirs) {
        if (dir == world::kUp) continue;
        const BlockState possible = dir == world::kDown ? standing : wall;
        if (possible != none && can_survive(possible, at)) return possible;  // (canPlace)
    }
    return none;
}

// BannerBlock / WallBannerBlock.canSurvive: on, or against, a block that is solid. (A head stands anywhere.)
bool Game::decor_survives(BlockState state, const BlockInfo& info, BlockPos pos) const {
    switch (info.kind) {
        case block_kind::kBanner: return world::is_solid(state_for_client({pos.x, pos.y - 1, pos.z}));
        case block_kind::kWallBanner:
            return world::is_solid(
                state_for_client(step(pos, world::opposite(wall_facing(state, info, props::horizontal::kFacingStride)))));
        default: return true;
    }
}

// BannerBlock / WallBannerBlock.updateShape: gone with what it stands on, or hangs against.
BlockState Game::decor_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir) const {
    const u32 holds = info.kind == block_kind::kBanner
                          ? static_cast<u32>(world::kDown)
                          : world::opposite(wall_facing(state, info, props::horizontal::kFacingStride));
    return dir == holds && !can_survive(state, pos) ? world::kAir : state;
}

// AbstractSkullBlock.neighborChanged: `powered` while a signal arrives - told to clients, and to nobody else.
void Game::head_neighbor_changed(BlockState state, const BlockInfo& info, BlockPos pos) {
    const u32 stride = info.kind == block_kind::kSkull ? props::skull::kPoweredStride : props::wall_skull::kPoweredStride;
    const bool powered = (state - info.first_state) / stride % 2 == 0;
    const bool signal = has_neighbour_signal(pos);
    if (signal == powered) return;
    set_block(pos, static_cast<BlockState>(signal ? state - stride : state + stride), kUpdateClients);
}

// NoteBlock.triggerEvent under a head that is no mob's (NoteBlockInstrument.CUSTOM_HEAD): the sound the head
// over it names (getCustomSoundId: SkullBlockEntity.getNoteBlockSound), as an event of no fixed range, three
// times as loud as a sound is. False: the head names none, and nothing is heard or shown.
bool Game::play_head_note(BlockPos note_block) {
    const BlockPos pos{note_block.x, note_block.y + 1, note_block.z};
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity) || !head_kind(world::block_info_of(world_.block(pos.x, pos.y, pos.z)).kind))
        return false;
    nbt::Doc doc;
    const nbt::Tag sound = kept_entry(gadgets_[ref->data].keep, "note_block_sound", doc);
    if (sound.type != nbt::kString) return false;
    const std::string name = nbt::to_utf8(sound.str());
    const double x = note_block.x + 0.5, y = note_block.y + 0.5, z = note_block.z + 0.5;
    const u32 n = static_cast<u32>(players_.size());
    const auto hears = [&](u32 i) {
        const double dx = x - ents_.x[i], dy = y - ents_.y[i], dz = z - ents_.z[i];
        return dx * dx + dy * dy + dz * dz < 48.0 * 48.0;
    };
    // (The name of a sound may be 32767 characters, and a note block says it as often as it is played, by a clock that needs
    // nobody too. A long one is paid for by the ground it stands on, for as many as hear it - or it is not heard. Those of
    // a resource pack are some thirty characters.)
    if (UNLIKELY(name.size() > entity::Tracker::kHeavyBytes)) {
        u64 hearers = 0;
        for (u32 i = 0; i < n; ++i) hearers += hears(i);
        const u64 cost = entity::Purses::framing(name.size()) + entity::Purses::copies(name.size(), hearers);
        if (hearers == 0 || !tracker_.purses().pay(tracker_.purses().ground(note_block.x >> 4, note_block.z >> 4, true), cost))
            return true;
    }
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold,
                 cb::SoundByName{name, cb::Sound::kSourceRecords, x, y, z, 3.0f, 1.0f, random()});
    for (u32 i = 0; i < n; ++i)
        if (hears(i)) out(i).append(scratch_.data, scratch_.len);
    return true;
}

}  // namespace server
