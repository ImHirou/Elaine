// SPDX-License-Identifier: GPL-3.0-or-later
// An entity, a block entity and a storage as one tag, read and written (server/commands/data_access.hpp): BlockDataAccessor,
// EntityDataAccessor and StorageDataAccessor (26.3).
//
// What each saves as is server/save/saved_tags.cpp's, and what each reads of a tag that of the function its maker goes by
// (load_block_entity; read_entity_tag and apply_entity_tag: server/save/entity_tags.cpp). What is here is what differs where it
// is there already: a block entity whose screen is open and whose comparators have a signal, an entity that has had ticks and
// that somebody sees. Vanilla's own load is the same method for both, and what follows of it is SynchedEntityData's, the level
// callback's and the next tick's to find: here who sees it is told what of it is another (Tracker::changed_since), whoever is at
// rest is woken, and it stands in the grids where it is now.
#include "server/commands/data_access.hpp"

#include "base/java_number.hpp"
#include "entity/tracker.hpp"
#include "server/entities/leashes.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/villager.hpp"
#include "server/save/tag_values.hpp"
#include "text/nbt_text.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using text::Text;
namespace block_kind = proto::gen::block_kind;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// Commands.performCommand, of what is no CommandSyntaxException: "Component.translatable("command.failed")" over the message.
Text failed(std::string_view message) { return tr("command.failed").hover_text(Text::literal(message)); }

Text too_large() { return Text::literal("That is more than this server keeps in one tag"); }

constexpr usize kMostShown = 65536;  // of a tag in one message (NbtUtils.toPrettyComponent)

Text not_supported(const std::string& what) { return Text::literal(what + " are not supported by this server yet"); }

void copy_tag(nbt::Tag tag, base::ByteBuf& out) {
    nbt::Writer w(out);
    w.root(tag.type);
    w.put_raw(tag.bytes());
}

}  // namespace

// ---------------------------------------------------------------------------- getData

bool Game::DataAccess::whole(Game& g, const DataTarget& target, DataWhole& out, Text& why) {
    out.root = {};
    out.bytes_.clear();
    if (target.kind == DataTarget::kStorage) {
        const Storages::Look at = g.shared_.storages().look(target.storage);
        nbt::Writer w(out.bytes_);
        w.root(nbt::kCompound);
        if (at.tag)
            at.tag->write(out.bytes_);
        else
            w.end_compound();
    } else if (target.kind == DataTarget::kEntity) {
        const u32 row = g.ents_.by_slot(target.slot);
        if (row == kNone) {
            why = tr("argument.entity.notfound.entity");
            return false;
        }
        g.save_entity(row, out.bytes_);
    } else {
        const BlockPos p = target.pos;
        Saved saved = g.save_block_entity(p.x, p.y, p.z, out.bytes_);
        if (saved == Saved::kUnknown && block_entity_known(g, p)) {
            out.bytes_.clear();
            saved = g.save_block_entity(p.x, p.y, p.z, out.bytes_);
        }
        if (saved != Saved::kOk) {
            why = saved == Saved::kNone ? tr("commands.data.block.invalid")
                                        : Text::literal("What this block entity holds is not known to this server yet");
            return false;
        }
    }
    if (out.doc_.parse({out.bytes_.data, out.bytes_.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
        why = Text::literal("The saved tag could not be read");
        return false;
    }
    out.root = out.doc_.root();
    return true;
}

bool Game::DataAccess::hold(std::span<const u8> tag, DataWhole& out) {
    out.bytes_.clear();
    out.root = {};
    out.bytes_.append(tag.data(), tag.size());
    if (out.doc_.parse({out.bytes_.data, out.bytes_.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
    out.root = out.doc_.root();
    return true;
}

void Game::DataAccess::along(nbt::Tag root, const nbt::Path* path, Want want, DataRead& out, u64* left) {
    std::string_view missing;
    out.found.clear();
    if (!path)
        out.found.assign(1, root);
    else if (!nbt::find(*path, root, out.found, missing, left))
        out.found.clear();
    out.missing = missing;
    out.count = static_cast<u32>(out.found.size());
    if (out.count == 1) {
        const nbt::Tag tag = out.found[0];
        out.type = tag.type;
        if (tag.numeric())
            out.number = tag.as_double();
        else
            out.size = tag.type == nbt::kString ? nbt::utf16_length(tag.str()) : tag.size();
        // (An array shows its first numbers however many there are.)
        const bool array = tag.collection() && tag.type != nbt::kList;
        if (want == Want::kShown && !array && tag.bytes().size() > kMostShown) out.found.clear();
    }
}

bool Game::DataAccess::read(Game& g, const DataTarget& target, const nbt::Path* path, Want want, DataRead& out, Text& why,
                            u64* left, usize most) {
    if (target.kind != DataTarget::kStorage) {
        if (!whole(g, target, out.whole_, why)) return false;
        along(out.whole_.root, path, want, out, left);
        return true;
    }
    out.found.clear();
    out.missing.clear();
    out.bytes_.clear();
    u32 copied = 0;
    {
        const Storages::Look at = g.shared_.storages().look(target.storage);
        const nbt::Tree none = nbt::Tree::empty(nbt::kCompound);
        std::vector<nbt::Spot> spots;
        std::deque<nbt::Tree> loose;
        std::string_view missing;
        nbt::Path all;
        nbt::find(path ? *path : all, at.tag ? *at.tag : none, spots, loose, missing, left);
        out.missing = missing;
        out.count = static_cast<u32>(spots.size());
        if (out.count == 1) {
            const nbt::Tree& tag = *spots[0].tag;
            out.type = tag.type();
            if (tag.numeric())
                out.number = tag.as_double();
            else
                out.size = tag.type() == nbt::kString ? nbt::utf16_length(tag.str()) : tag.size();
        }
        if (want == Want::kSize || out.count == 0 || (want == Want::kShown && out.count != 1)) return true;
        // A list of them, whatever each is: what is none is wrapped, and so is what would be taken for a wrapper.
        nbt::Writer w(out.bytes_);
        w.root(nbt::kList);
        w.begin_list(nbt::kCompound, out.count);
        for (const nbt::Spot& s : spots) {
            const usize before = out.bytes_.len;
            w.entry(s.tag->type(), {});
            const bool fits = want == Want::kShown ? s.tag->write_shown(out.bytes_, kMostShown) : s.tag->write(out.bytes_, most);
            if (!fits) {
                out.bytes_.len = static_cast<u32>(before);
                break;
            }
            w.end_compound();
            most -= std::min(most, out.bytes_.len - before);  // (what wraps it is ours)
            ++copied;
        }
    }
    if (copied == 0) return true;
    store_be32(out.bytes_.data + 2, copied);
    // (One further down than it was: in a list, and wrapped.)
    constexpr nbt::Limits kDeeper{nbt::kTrusted.quota, nbt::kTrusted.depth + 2};
    if (out.doc_.parse({out.bytes_.data, out.bytes_.len}, nbt::Form::kNameless, kDeeper) != nbt::Error::kNone) {
        why = Text::literal("The saved tag could not be read");
        return false;
    }
    for (const nbt::Tag t : out.doc_.root().elements()) out.found.push_back(t);
    return true;
}

bool Game::DataAccess::members(Game& g, const DataTarget& target, const nbt::Path* path, std::span<const std::string> names,
                               DataRead& read, base::ByteBuf& out, Text& why) {
    nbt::Writer w(out);
    if (target.kind != DataTarget::kStorage) {
        if (!whole(g, target, read.whole_, why)) return false;
        along(read.whole_.root, path, Want::kSize, read);
        if (read.count != 1 || read.type != nbt::kCompound) return true;
        w.root(nbt::kCompound);
        for (const std::string& name : names)
            if (const nbt::Tag tag = read.found[0].get(name)) w.put_raw(name, tag.type, tag.bytes());
        w.end_compound();
        return true;
    }
    const Storages::Look at = g.shared_.storages().look(target.storage);
    const nbt::Tree none = nbt::Tree::empty(nbt::kCompound);
    std::vector<nbt::Spot> spots;
    std::deque<nbt::Tree> loose;
    std::string_view missing;
    const nbt::Path all;
    nbt::find(path ? *path : all, at.tag ? *at.tag : none, spots, loose, missing);
    read.missing = missing;
    read.count = static_cast<u32>(spots.size());
    if (read.count != 1) return true;
    const nbt::Tree& tag = *spots[0].tag;
    read.type = tag.type();
    if (read.type != nbt::kCompound) return true;
    w.root(nbt::kCompound);
    for (const std::string& name : names)
        if (const nbt::Tree* const its = tag.get(name)) {
            w.entry(its->type(), name);
            its->write(out);
        }
    w.end_compound();
    return true;
}

bool Game::DataAccess::get(Game& g, const DataTarget& target, base::ByteBuf& out, Text& why) {
    DataWhole data;
    if (!whole(g, target, data, why)) return false;
    copy_tag(data.root, out);
    return true;
}

// ---------------------------------------------------------------------------- setData

bool Game::DataAccess::set(Game& g, const DataTarget& target, nbt::Tag data, Text& why) {
    if (target.kind == DataTarget::kBlock) return set_block(g, target.pos, data, why);
    if (target.kind == DataTarget::kEntity) return set_entity(g, target.slot, data, why);
    if (g.shared_.storages().put(target.storage, data)) return true;
    why = too_large();
    return false;
}

Text Game::DataAccess::said_of(const nbt::Edit& edit) {
    using Fault = nbt::Edit::Fault;
    switch (edit.fault()) {
        case Fault::kNone: break;
        case Fault::kNothingFound: return tr("arguments.nbtpath.nothing_found").arg(edit.words());
        case Fault::kTooDeep: return tr("arguments.nbtpath.too_deep");
        case Fault::kExpectedList: return tr("commands.data.modify.expected_list").arg(edit.words());
        case Fault::kExpectedObject: return tr("commands.data.modify.expected_object").arg(edit.words());
        case Fault::kInvalidIndex: return tr("commands.data.modify.invalid_index").arg(edit.index());
        case Fault::kNoPath: return failed("Index -1 out of bounds for length 0");
        case Fault::kTooLarge: return too_large();
    }
    return tr("commands.data.merge.failed");  // ERROR_MERGE_UNCHANGED
}

bool Game::DataAccess::change(Game& g, const DataTarget& target, bool anyway, i32 (*edit)(void*, nbt::Edit&), void* fn,
                              i32& count, Text& why) {
    nbt::Edit e;
    const auto sets = [&] { return count != 0 || (anyway && e.fault() == nbt::Edit::Fault::kNone); };
    if (target.kind == DataTarget::kStorage) {
        count = g.shared_.storages().change(target.storage, e, anyway, [&](nbt::Edit& on) { return edit(fn, on); });
        if (!sets()) why = said_of(e);
        return sets();
    }
    base::ByteBuf bytes;
    {
        DataWhole data;
        if (!whole(g, target, data, why)) return false;
        usize weighs = 0;
        nbt::Tree tree(data.root, weighs);
        e.begin(tree, weighs);
        count = edit(fn, e);
        if (!sets()) {
            why = said_of(e);
            return false;
        }
        nbt::Writer(bytes).root(nbt::kCompound);
        tree.write(bytes);
    }
    nbt::Doc doc;
    if (doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) {
        why = tr("arguments.nbtpath.too_deep");
        return false;
    }
    return set(g, target, doc.root(), why);
}

void Game::DataAccess::store(Game& g, const DataTarget& target, const nbt::Path& path, nbt::Tag value) {
    i32 count = 0;
    Text why;
    const auto put = [](void* what, nbt::Edit& e) {
        const auto& [at, tag] = *static_cast<std::pair<const nbt::Path&, nbt::Tag>*>(what);
        return e.set(at, tag);
    };
    std::pair<const nbt::Path&, nbt::Tag> what{path, value};
    change(g, target, true, put, &what, count, why);
}

// ---------------------------------------------------------------------------- what is said

Text Game::DataAccess::modified(Game& g, const DataTarget& target) {
    switch (target.kind) {
        case DataTarget::kBlock: return tr("commands.data.block.modified").arg(target.pos.x).arg(target.pos.y).arg(target.pos.z);
        case DataTarget::kEntity: {
            const u32 row = g.ents_.by_slot(target.slot);
            return tr("commands.data.entity.modified").arg(row != kNone ? g.display_name(row) : Text());
        }
        case DataTarget::kStorage: break;
    }
    return tr("commands.data.storage.modified").arg(target.storage);
}

Text Game::DataAccess::printed(Game& g, const DataTarget& target, const DataRead& read) {
    Text out;
    switch (target.kind) {
        case DataTarget::kBlock:
            out = tr("commands.data.block.query").arg(target.pos.x).arg(target.pos.y).arg(target.pos.z);
            break;
        case DataTarget::kEntity: {
            const u32 row = g.ents_.by_slot(target.slot);
            out = tr("commands.data.entity.query").arg(row != kNone ? g.display_name(row) : Text());
            break;
        }
        case DataTarget::kStorage: out = tr("commands.data.storage.query").arg(target.storage); break;
    }
    if (read.found.empty())
        out.arg(Text::literal("(more than one message shows)"));
    else
        out.arg(text::pretty_nbt(read.found[0]));
    return out;
}

Text Game::DataAccess::scaled(Game& g, const DataTarget& target, const nbt::Path& path, double scale, i32 value) {
    Text t;
    switch (target.kind) {
        case DataTarget::kBlock:
            t = tr("commands.data.block.get").arg(path.text).arg(target.pos.x).arg(target.pos.y).arg(target.pos.z);
            break;
        case DataTarget::kEntity: {
            const u32 row = g.ents_.by_slot(target.slot);
            t = tr("commands.data.entity.get").arg(path.text).arg(row != kNone ? g.display_name(row) : Text());
            break;
        }
        case DataTarget::kStorage: t = tr("commands.data.storage.get").arg(path.text).arg(target.storage); break;
    }
    t.arg(base::java_format_fixed(scale, 2)).arg(value);
    return t;
}

// ---------------------------------------------------------------------------- a block entity

namespace {

// The block entity that is kept as a tag this server could not read all of, or of which nothing but its place is known, made
// one of its own out of `tag`. False: there is something in that it does not read, and it is what it was.
bool adopt(auto&& remove, auto&& add, auto&& take, auto&& drop) {
    u32 data = 0;
    if (!remove(data)) return false;
    if (take()) {
        drop(data);
        return true;
    }
    add(data);
    return false;
}

}  // namespace

// One that generation knew to be there and no more of: it is as its class makes a new one.
bool Game::DataAccess::block_entity_known(Game& g, BlockPos p) {
    const world::BlockEntityRef* ref = g.world_.block_entity(p.x, p.y, p.z);
    if (!ref || !(ref->data & kOpaqueBlockEntity)) return false;
    const world::BlockState state = g.world_.block(p.x, p.y, p.z);
    const u32 type = ref->type, kind = world::block_info_of(state).kind;
    const u8 none[] = {nbt::kCompound, nbt::kEnd};
    return adopt([&](u32& data) { return g.world_.remove_block_entity(p.x, p.y, p.z, data); },
                 [&](u32 data) { g.world_.add_block_entity(p.x, p.y, p.z, type, data); },
                 [&] { return g.adopt_kept_block_entity(p, state, type, none); },
                 [&](u32 data) { g.free_block_entity(kind, data); });
}

// PistonMovingBlockEntity.loadAdditional. How far it has come is any float, and what is pushed on its way is looked for about
// where that is: it is held to a hundred blocks before its place, where it is as good as nowhere, and to its end.
bool Game::DataAccess::set_moving_piston(Game& g, u32 data, nbt::Tag tag) {
    MovingPiston& m = g.moving_[data];
    world::BlockState moved = world::kAir;  // DEFAULT_BLOCK_STATE
    block_state_of(tag.get("blockState"), moved);
    const nbt::Tag facing = tag.get("facing");  // Direction.LEGACY_ID_CODEC: "from3DDataValue"
    const i32 of = facing.numeric() ? static_cast<i8>(facing.as_int()) % 6 : 0;
    const float progress = float_or(tag, "progress", 0.0f);
    m.moved = moved;
    m.direction = static_cast<u8>(of < 0 ? -of : of);
    m.progress = m.progress_o = progress > -100.0f ? std::min(progress, 1.0f) : progress <= -100.0f ? -100.0f : 0.0f;
    m.extending = bool_or(tag, "extending", false);
    m.source = bool_or(tag, "source", false);
    g.show_moving_piston(data);
    return true;
}

bool Game::DataAccess::set_block(Game& g, BlockPos p, nbt::Tag tag, Text& why) {
    const world::BlockEntityRef* ref = g.world_.block_entity(p.x, p.y, p.z);
    if (!ref) {
        why = tr("commands.data.block.invalid");
        return false;
    }
    const world::BlockState state = g.world_.block(p.x, p.y, p.z);
    const u32 kind = world::block_info_of(state).kind, type = ref->type;
    if (ref->data & kOpaqueBlockEntity) {
        base::ByteBuf bytes;
        copy_tag(tag, bytes);
        if (!adopt([&](u32& data) { return g.world_.remove_block_entity(p.x, p.y, p.z, data); },
                   [&](u32 data) { g.world_.add_block_entity(p.x, p.y, p.z, type, data); },
                   [&] { return g.adopt_kept_block_entity(p, state, type, {bytes.data, bytes.len}); },
                   [&](u32 data) { g.free_block_entity(kind, data); })) {
            why = not_supported("Block entities that were imported as they are");
            return false;
        }
    } else if (kind == block_kind::kMovingPiston) {
        set_moving_piston(g, ref->data, tag);
    } else {
        bool changed = false;
        std::string what;
        const Loaded loaded = g.load_block_entity(p, tag, true, changed, what);
        if (loaded != Loaded::kOk) {
            why = loaded == Loaded::kRefused ? not_supported(what) : tr("commands.data.block.invalid");
            return false;
        }
    }
    // "entity.setChanged(); level.sendBlockUpdated(pos, state, state, 3)" - whatever of it is another: the chunk is to be
    // written, who reads what it holds from outside reads it again, and who sees it is sent the block and its data.
    ref = g.world_.block_entity(p.x, p.y, p.z);
    if (!ref) return true;  // (a load may set its block: StructureBlockEntity.updateBlockState)
    // RandomizableContainerBlockEntity.getItem: "unpackLootTable(null)" - whoever has it open looks into it every tick.
    if (chest_kind(kind) && !(ref->data & kOpaqueBlockEntity) && g.chests_[ref->data].open != 0 && g.has_loot_table(ref->data))
        g.unpack_loot(ref->data);
    g.world_.mark_dirty(p.x, p.z);
    if (kind == block_kind::kBeehive) g.hive_fire_near(p);  // BeehiveBlockEntity.setChanged
    g.container_changed(p);
    if (kind == block_kind::kShelf)  // ShelfBlockEntity.setChanged: "setChanged(GameEvent.BLOCK_ACTIVATE)"
        g.game_event(gen::game_event::kBlockActivate, p, kNone, g.world_.block(p.x, p.y, p.z));
    g.world_.block_changed(p.x, p.y, p.z);
    return true;
}

// ---------------------------------------------------------------------------- an entity

// Entity.setPosRaw and reapplyPosition, of any that is no player: it is there, in every grid that has it - and what lay or stood
// against it where it was looks again. Nobody gets off it, nobody it sits on goes along: where they are is their next tick's.
void Game::DataAccess::put(Game& g, u32 slot, const double at[3]) {
    const u32 row = g.ents_.by_slot(slot), type = g.ents_.type[row];
    if (at[0] == g.ents_.x[row] && at[1] == g.ents_.y[row] && at[2] == g.ents_.z[row]) return;
    g.wake_touching(g.box_of(row), slot);
    if (entity::is_attached(type)) return g.hung_goes(slot, at[0], at[1], at[2]);
    if (type == entity_type::kShulker) return g.shulker_set_pos(row, at[0], at[1], at[2]);
    if (entity::is_cart(type)) g.carts_.find(slot)->was_somewhere = false;  // "lastKnownPosition = null"
    double there[3] = {at[0], at[1], at[2]};
    if (type == entity_type::kLeashKnot)  // (BlockAttachedEntity.setPos: in the middle of its block)
        leash::knot_place({floor_int(at[0]), floor_int(at[1]), floor_int(at[2])}, there);
    g.snap_mob(row, there[0], there[1], there[2]);
    if (g.is_shot(slot)) {
        g.move_in_target_grid(slot, at[0], at[2]);
        if (UNLIKELY(g.shot_cells_kept_)) g.move_in_shot_cells(slot);
    }
}

bool Game::DataAccess::set_entity(Game& g, u32 slot, nbt::Tag tag, Text& why) {
    u32 row = g.ents_.by_slot(slot);
    if (row == kNone) {
        why = tr("argument.entity.notfound.entity");
        return false;
    }
    if (row < g.players_.size()) {
        why = tr("commands.data.entity.invalid");  // ERROR_NO_PLAYERS
        return false;
    }
    const u32 type = g.ents_.type[row];
    // Entity.load, of what is no Entity's own to be: all of the tag is read before anything of it is done, and what this server
    // does not read is refused in words of our own.
    EntityTag read;
    std::string what;
    if (!read_entity_tag(type, tag, read, what)) {
        why = not_supported(what);
        return false;
    }
    read.live = true;
    g.keep_untold_trade(row, read);
    // "read("Pos", Vec3.CODEC).orElse(Vec3.ZERO)" - one that was taken away is nought, too -, clamped; one that is no number is
    // "IllegalStateException("Entity has invalid position")", which the report around it hides.
    double at[3] = {0.0, 0.0, 0.0};
    if (!place_in_tag(tag, at)) {
        why = failed("Loading entity NBT");
        return false;
    }
    // "read("Motion", Vec3.CODEC).orElse(Vec3.ZERO)", "read("Rotation", Vec2.CODEC).orElse(Vec2.ZERO)" (one with a number in it
    // that is none is read, and taken by nobody: read_entity_tag).
    double v[3];
    if (!doubles_of(tag.get("Motion"), v)) read.motion[0] = read.motion[1] = read.motion[2] = 0.0, read.has_motion = true;
    if (!tag.get("Rotation")) read.yaw = read.pitch = 0.0f, read.has_yaw = read.has_pitch = true;
    // ItemEntity.readAdditionalSaveData: "if (getItem().isEmpty()) discard()". (One that was made without a stack is gone with
    // its first tick, and has none of what an item has here.)
    if (type == entity_type::kItem && (slot >= g.item_of_slot_.size() || g.item_of_slot_[slot] == kNone)) {
        why = not_supported("Items that were summoned without a stack");
        return false;
    }
    if (type == entity_type::kItem && read.item.empty()) {
        g.remove_entity(slot);
        return true;
    }

    entity::Tracker::Values before;
    g.tracker_.values(row, before);
    const u32 due = g.ents_.dirty[row];  // (what was to be told of it anyway)
    const i32 air = g.ents_.air(row);
    const bool living = entity_type::kInfo[type].living;

    g.tracker_.answers_for(row);  // (what of it has a size is told out of the purse of whoever typed this)
    put(g, slot, at);
    row = g.ents_.by_slot(slot);
    // ---- what a class keeps beside its row (what its maker sets of a tag: Game::make_tagged)
    bool stack_set = false;  // "entityData.set(DATA_ITEM, stack)": another object each time, and told each time
    if (type == entity_type::kItem) {
        const u32 k = g.item_of_slot_[slot];
        g.ents_.set_item(row, std::move(read.item));
        read.item = {};
        // (As of now, where a new one is of its first tick: set_item_state.)
        const auto born = g.item_born_[k];
        g.item_born_[k] = static_cast<std::remove_cv_t<decltype(born)>>(g.entity_tick_);
        g.set_item_state(slot, read.pickup_delay, read.item_age, read.item_health);
        g.item_born_[k] = born;
        stack_set = true;
    } else if (type == entity_type::kFallingBlock) {
        g.ents_.block_state[row] = read.has_falling ? read.falling : static_cast<world::BlockState>(gen::block::kSand);
        g.falling_[slot].time = read.falling_time;
        g.falling_told(slot, read);
    } else if (slot < g.orbs_.size() && g.orbs_[slot].alive) {
        Orb& orb = g.orbs_[slot];
        orb.count = read.orb_count, orb.age = read.orb_age, orb.health = static_cast<i16>(read.orb_health);
        g.ents_.set_orb_value(row, read.orb_value);
    } else if (type == entity_type::kTnt) {
        g.ents_.set_fuse(row, read.fuse);
        if (!read.lit_by.some) g.tnt_lit_.drop(slot);
    } else if (g.is_shot(slot)) {
        const u8 kind = g.shots_[slot].kind;
        if (has_item(kind) && read.item.empty()) read.item = default_shot_item(kind);
        stack_set = has_item(kind) && !arrow_kind(kind);
        g.apply_shot_tag(slot, read);
    } else if (entity::is_frame(type)) {
        stack_set = !read.item.empty() || !g.ents_.item[row].empty();
    }
    CloudTag cloud = std::move(read.cloud);
    ItemSpawnerTag item_spawner = std::move(read.item_spawner);
    // ---- what every entity has, and a mob's mind
    g.apply_entity_tag(slot, std::move(read));
    row = g.ents_.by_slot(slot);
    if (row == kNone) return true;
    if (g.is_item_spawner(slot)) g.load_item_spawner(slot, std::move(item_spawner)), stack_set = true;
    if (g.is_cloud(slot)) g.load_cloud(slot, std::move(cloud));

    // ---- who sees it is told what of it is another; and its next tick is one.
    u32 told = due | g.tracker_.changed_since(row, before) | (g.ents_.dirty[row] & entity::kPassengersDirty);
    if (g.ents_.air(row) != air) told |= 1u << gen::entity_data::entity::kAirSupply;
    if (stack_set)
        told |=
            1u << (entity::is_frame(type) ? u32{gen::entity_data::item_frame::kItem} : u32{gen::entity_data::item_entity::kItem});
    g.ents_.dirty[row] = told;
    g.ents_.flags[row] |= entity::flag::kNeedsSync;  // "needsSync = true"
    if (living) g.grew_wider(row);                   // (or is narrower by now)
    g.wake(slot);
    // Villager.postDataManipulated: "Player tradingPlayer = getTradingPlayer(); if (tradingPlayer != null)
    // updateSpecialPrices(tradingPlayer)".
    if (type == entity_type::kVillager)
        if (const u32 pi = g.trading_player(row); pi != kNone) Villagers::update_special_prices(g, row, pi);
    return true;
}

}  // namespace server
