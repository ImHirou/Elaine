// SPDX-License-Identifier: GPL-3.0-or-later
// The bee nest and the beehive: the honey they fill with, what shears and a bottle take of it, the bees in them and
// how those come out.
//
// Vanilla's (26.3), read in the jar:
//   BeehiveBlock (useItemOn, releaseBeesAndResetHoneyLevel, resetHoneyLevel, playerWillDestroy, playerDestroy,
//   getDrops, onExplosionHit, updateShape, getAnalogOutputSignal, getCloneItemStack, getStateForPlacement,
//   dropHoneycomb), BeehiveBlockEntity (serverTick, tickOccupants, releaseOccupant, releaseAllOccupants,
//   emptyAllLivingFromHive, isFireNearby, setChanged, loadAdditional, saveAdditional, the implicit BEES component,
//   IGNORED_BEE_TAGS), its Occupant (createEntity, setBeeReleaseData) and BeeData (tick), CampfireBlock.isSmokeyPos.
//
// A bee in a hive is the tag it was saved as: what the BEES component holds, kept as that component's value is on
// the wire (Hive::Bee) and written as vanilla's codec writes it. A hive counts the ticks each of its bees has been
// in, and one whose time is up leaves - as vanilla's would, unless it is night or rain (BEES_STAY_IN_HIVE) or its
// front is blocked - only once its type has a mind (mobs::kMobOf): a bee without one cannot come back, and stays in
// as at night (the user's call, 2026-12-13). What makes them leave at once - the hive broken, fire beside it, honey
// taken without smoke under it, an explosion of TNT, a creeper or a wither - lets them out all the same, as bees that
// hover where they came out (NoGravity, as vanilla makes them) and wait for the mob: none is lost.
//
// Not here: bees that are angered (a bee with a mind has a target), a bee's own keys (hive_pos, HasNectar,
// flower_pos... - kept in the hive, not on the entity until the bee mob is there), BEES_STAY_IN_HIVE,
// statistics, the advancement, the honey that drips (the client's).
#include <algorithm>
#include <bitset>
#include <string>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/tool.hpp"
#include "nbt/nbt.hpp"
#include "server/commands/command.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace comp = item::component;
namespace fire = proto::gen::props::campfire;

namespace {

constexpr u32 kFacingStride = 6;  // the state: facing (north, south, west, east), then honey_level 0..5
constexpr i32 kMaxHoney = 5;      // BeehiveBlock.MAX_HONEY_LEVELS

i32 honey_of(BlockState s) { return static_cast<i32>((s - world::block_info_of(s).first_state) % kFacingStride); }
u32 facing_of(BlockState s) { return world::kNorth + (s - world::block_info_of(s).first_state) / kFacingStride; }
BlockState with_honey(BlockState s, i32 honey) { return static_cast<BlockState>(s - honey_of(s) + honey); }

// BeehiveBlockEntity.IGNORED_BEE_TAGS: what a bee that leaves does not take out of its tag.
constexpr std::string_view kIgnored[] = {"Air",
                                         "drop_chances",
                                         "equipment",
                                         "Brain",
                                         "CanPickUpLoot",
                                         "DeathTime",
                                         "fall_distance",
                                         "FallFlying",
                                         "Fire",
                                         "HurtTime",
                                         "LeftHanded",
                                         "Motion",
                                         "NoGravity",
                                         "OnGround",
                                         "PortalCooldown",
                                         "Pos",
                                         "Rotation",
                                         "sleeping_pos",
                                         "CannotEnterHiveTicks",
                                         "TicksSincePollination",
                                         "CropsGrownSincePollination",
                                         "hive_pos",
                                         "Passengers",
                                         "leash",
                                         "UUID"};
bool ignored(std::string_view key) { return std::find(std::begin(kIgnored), std::end(kIgnored), key) != std::end(kIgnored); }

// EntityTypeTags.BEEHIVE_INHABITORS: what a hive lets out (Occupant.createEntity: anything else is nothing).
bool inhabits(u32 type) {
    static const std::bitset<entity_type::kCount> of = [] {
        std::bitset<entity_type::kCount> set;
        std::vector<u16> members;
        if (cmd::tag_members("minecraft:entity_type", "minecraft:beehive_inhabitors", members))
            for (const u16 t : members) set.set(t);
        return set;
    }();
    return type < entity_type::kCount && of[type];
}

// CampfireBlock.isLitCampfire: of #campfires, and lit.
bool lit_campfire(BlockState s) {
    const BlockInfo& info = world::block_info_of(s);
    return info.kind == block_kind::kCampfire && (s - info.first_state) / fire::kLitStride % 2 == 0;
}

// The tag a bee is kept as: a compound, as a tag of its own (type, payload).
nbt::Tag bee_tag(const Hive::Bee& bee, nbt::Doc& doc) {
    if (doc.parse(bee.tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return {};
    return doc.root();
}

// Bees.STREAM_CODEC, read: the occupants of a BEES value.
bool bees_from_wire(std::span<const u8> value, std::vector<Hive::Bee>& out) {
    Reader r(value);
    out.clear();
    for (u32 n = r.varint(); n > 0 && r.ok; --n) {
        Hive::Bee bee;
        bee.type = r.varint();
        nbt::Doc doc;
        if (!r.ok || doc.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        bee.tag.assign(r.p, r.p + doc.size());
        r.p += doc.size();
        bee.ticks = static_cast<i32>(r.varint());
        bee.least = static_cast<i32>(r.varint());
        out.push_back(std::move(bee));
    }
    return r.ok && r.done();
}
// ...and written.
void bees_to_wire(const std::vector<Hive::Bee>& bees, base::ByteBuf& out) {
    out.clear();
    u8* p = out.reserve(kVarIntMaxBytes);
    out.commit(put_varint(p, static_cast<u32>(bees.size())));
    for (const Hive::Bee& bee : bees) {
        out.commit(put_varint(out.reserve(kVarIntMaxBytes), bee.type));
        out.append(bee.tag.data(), bee.tag.size());
        p = out.reserve(2 * kVarIntMaxBytes);
        p = put_varint(p, static_cast<u32>(bee.ticks));
        out.commit(put_varint(p, static_cast<u32>(bee.least)));
    }
}

}  // namespace

// ---------------------------------------------------------------------------- the entries

Hive* Game::hive_of(u32 gadget) {
    const i32 entry = gadgets_[gadget].value - 1;
    return entry >= 0 && static_cast<usize>(entry) < hives_.size() && hives_[entry].gadget == gadget ? &hives_[entry] : nullptr;
}

void Game::new_hive(u32 gadget) {
    u32 entry;
    if (!hive_free_.empty()) {
        entry = hive_free_.back();
        hive_free_.pop_back();
    } else {
        entry = static_cast<u32>(hives_.size());
        hives_.emplace_back();
    }
    hives_[entry] = {};
    hives_[entry].gadget = gadget;
    gadgets_[gadget].value = static_cast<i32>(entry) + 1;
}

void Game::hive_freed(u32 gadget) {
    if (Hive* h = hive_of(gadget)) {
        *h = {};
        hive_free_.push_back(static_cast<u32>(h - hives_.data()));
    }
}

// ---------------------------------------------------------------------------- what it keeps

// BeehiveBlockEntity.loadAdditional: its bees ("input.read("bees", LIST_CODEC).orElse(List.of())": a list that does
// not read is none) and the flower it knows. False: nothing of what the tag says is this server's to refuse - the
// reading is as lenient as vanilla's.
bool Game::read_hive_tag(nbt::Tag tag, Hive& out) {
    out.bees.clear();
    out.has_flower = false;
    base::ByteBuf wire;
    if (const nbt::Tag bees = tag.get("bees"); bees && item::value_from_nbt(comp::kBees, bees, wire) == item::Verdict::kOk &&
                                               !bees_from_wire({wire.data, wire.len}, out.bees))
        out.bees.clear();
    out.has_flower = three_ints(tag.get("flower_pos"), out.flower);
    return true;
}

// saveAdditional: "bees" - always, a list of none too - then "flower_pos" if it knows one.
void Game::write_hive(const Hive& hive, nbt::Writer& w) const {
    base::ByteBuf wire;
    bees_to_wire(hive.bees, wire);
    item::value_to_nbt(comp::kBees, {wire.data, wire.len}, w, "bees");
    if (hive.has_flower) w.put_int_array("flower_pos", hive.flower);
}

void Game::hive_record(u32 gadget, base::ByteBuf& out) const {
    out.clear();
    const Hive* h = const_cast<Game*>(this)->hive_of(gadget);
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    if (h) write_hive(*h, w);
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[gadget].keep, "components", doc); components.type == nbt::kCompound)
        w.put_raw("components", nbt::kCompound, components.bytes());
    w.end_compound();
}

// BeehiveBlockEntity.collectImplicitComponents: its bees, as the BEES component.
bool Game::hive_bees_component(BlockPos pos, base::ByteBuf& out) const {
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return false;
    const Hive* h = const_cast<Game*>(this)->hive_of(ref->data);
    if (!h) return false;
    bees_to_wire(h->bees, out);
    return true;
}

// BlockEntity.applyComponents of a hive: its bees are the stack's (applyImplicitComponents: none where it has none),
// the rest of the patch its components - and then BlockItem.place's setChanged: fire about it lets them out.
void Game::hive_from_stack(BlockPos pos, const ItemStack& stack) {
    using State = item::Patches::State;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const u32 gadget = ref->data;
    Hive* h = hive_of(gadget);
    if (!h) return;
    h->bees.clear();
    if (const item::Patches::Found bees = item::effective(stack, comp::kBees); bees.state == State::kSet)
        if (!bees_from_wire(bees.value, h->bees)) h->bees.clear();
    base::ByteBuf rest, map;
    nbt::Writer w(rest), mw(map);
    w.root(nbt::kCompound);
    u32 components = 0;
    if (stack.patch()) {
        for (const item::Patches::Entry& e : item::patches().entries(stack.patch())) {
            const bool taken = e.type == comp::kBlockEntityData || e.type == comp::kBlockState || e.type == comp::kBees;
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
    drop_kept(gadgets_[gadget].keep);
    if (components) gadgets_[gadget].keep = keep_tag({rest.data, rest.len});
    world_.mark_dirty(pos.x, pos.z);
    hive_fire_near(pos);
}

namespace {

// A bee leaves by itself only if it could come back: its type has a mind (the user's call - see release_bee).
bool comes_back(u32 type) { return type < entity_type::kCount && gen::mobs::kMobOf[type] != gen::mobs::kNoMob; }

}  // namespace

// ---------------------------------------------------------------------------- bees that leave

// BeehiveBlockEntity.releaseOccupant: one bee out of the hive - or not, and it stays in.
bool Game::release_bee(BlockPos pos, BlockState state, const Hive::Bee& bee, BeeRelease why, const Hive& hive) {
    (void)hive;  // (the flower it knows goes to a bee that knows none: a bee with a mind)
    if (why != BeeRelease::kEmergency) {
        // "environmentAttributes BEES_STAY_IN_HIVE" (night, rain): not here - and a bee whose type has no mind stays in
        // too, for it could not come back (the user's call).
        if (!comes_back(bee.type)) return false;
    }
    const u32 facing = facing_of(state);
    const BlockPos front{pos.x + world::kStepX[facing], pos.y, pos.z + world::kStepZ[facing]};
    bool dynamic = false;
    const bool blocked = !world::collision_boxes(world_.block(front.x, front.y, front.z), dynamic).empty();
    if (blocked && why != BeeRelease::kEmergency) return false;
    // Occupant.createEntity: the tag without the keys a bee leaves behind - "loadEntityRecursive(..., LOAD)" - of what
    // inhabits a hive alone; then setNoGravity(true), and a bee's age and love go on by the ticks it was in.
    nbt::Doc doc;
    const nbt::Tag tag = bee_tag(bee, doc);
    if (tag.type != nbt::kCompound || !inhabits(bee.type) || UNLIKELY(ents_.full())) return false;
    const bool is_bee = bee.type == entity_type::kBee;
    const bool locked = bool_or(tag, "AgeLocked", false);
    i32 age = int_or(tag, "Age", 0);
    const i32 love = int_or(tag, "InLove", 0);
    // (Java's ints wrap, and a tag may hold any: java_add, java_sub.)
    if (is_bee && !locked)
        age = age < 0 ? std::min(0, java_add(age, bee.ticks)) : age > 0 ? std::max(0, java_sub(age, bee.ticks)) : 0;
    const auto built = [&](bool as_grown) {
        base::ByteBuf out;
        nbt::Writer w(out);
        w.root(nbt::kCompound);
        for (const nbt::Tag e : tag.entries()) {
            const std::string name = nbt::to_utf8(e.name());
            if (ignored(name) || (is_bee && (name == "Age" || name == "InLove")) || name == "id") continue;
            w.put_raw(name, e.type, e.bytes());
        }
        if (is_bee) {
            w.put_int("Age", as_grown ? std::max(age, 0) : age);
            w.put_int("InLove", std::max(0, java_sub(love, bee.ticks)));
        }
        w.put_byte("NoGravity", 1);
        w.end_compound();
        return out;
    };
    // HONEY_DELIVERED: "bee.dropOffNectar()", and a hive's honey one more - two, one time in a hundred.
    if (why == BeeRelease::kHoneyDelivered && world::block_info_of(state).kind == block_kind::kBeehive) {
        const i32 honey = honey_of(state);
        if (honey < kMaxHoney) {
            i32 more = random_int(100) == 0 ? 2 : 1;
            if (honey + more > kMaxHoney) --more;
            set_block(pos, with_honey(state, honey + more));
        }
    }
    // Where it comes out: before the front, half a block and half its width out - or in the middle of a hive whose
    // front is blocked - its middle at the hive's.
    const entity_type::Info& dims = entity_type::kInfo[bee.type];
    const double delta = blocked ? 0.0 : 0.55 + static_cast<double>(dims.width / 2.0f);
    const double x = pos.x + 0.5 + delta * world::kStepX[facing];
    const double y = pos.y + 0.5 - static_cast<double>(dims.height / 2.0f);
    const double z = pos.z + 0.5 + delta * world::kStepZ[facing];
    play_sound(gen::sound::kBlockBeehiveExit, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    // (A young bee is no body this server knows: it comes out grown, rather than not at all.)
    std::string refused;
    for (const bool as_grown : {false, true}) {
        const base::ByteBuf bytes = built(as_grown);
        nbt::Doc made;
        if (made.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return false;
        refused.clear();
        // (LivingEntity's constructor turns it at random - by a number of degrees that is no more than 2π.)
        if (const u32 out = summon(bee.type, x, y, z, made.root(), refused, random_float() * 6.2831855f); out != kNone) {
            game_event(events::kBlockChange, pos, ents_.by_slot(out), world_.block(pos.x, pos.y, pos.z));
            return true;
        }
        if (!is_bee || age >= 0) break;
    }
    LOG_DEBUG("a bee did not leave its hive at %d, %d, %d: %s", pos.x, pos.y, pos.z, refused.c_str());
    return false;
}

// releaseAllOccupants, of emptyAllLivingFromHive: each that leaves is out of the list; the hive is saved again if any
// did. (What a player who let them out is to them - a target, or a time to stay out - is a mind's.)
u32 Game::release_bees(BlockPos pos, BlockState state, Hive& hive, BeeRelease why) {
    const u32 gadget = hive.gadget;
    std::vector<Hive::Bee> bees = std::move(hive.bees);
    std::vector<Hive::Bee> stay;
    u32 left = 0;
    for (const Hive::Bee& bee : bees) {
        if (release_bee(pos, state, bee, why, hive))
            ++left;
        else
            stay.push_back(bee);
    }
    if (Hive* h = hive_of(gadget)) h->bees = std::move(stay);  // (the entry may have moved: a summon is no hive)
    if (left) world_.mark_dirty(pos.x, pos.z);
    return left;
}

// BeehiveBlockEntity.setChanged: "if (isFireNearby()) emptyAllLivingFromHive(null, state, EMERGENCY)" - fire in the
// 3 x 3 x 3 about it. ("instanceof FireBlock": SoulFireBlock is a BaseFireBlock and no FireBlock - soul fire lets
// no bee out, here or in updateShape.)
void Game::hive_fire_near(BlockPos pos) {
    bool fire_near = false;
    for (i32 dy = -1; dy <= 1 && !fire_near; ++dy)
        for (i32 dz = -1; dz <= 1 && !fire_near; ++dz)
            for (i32 dx = -1; dx <= 1 && !fire_near; ++dx) {
                const u32 kind = world::block_info_of(world_.block(pos.x + dx, pos.y + dy, pos.z + dz)).kind;
                fire_near = kind == block_kind::kFire;
            }
    if (!fire_near) return;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    if (Hive* h = hive_of(ref->data)) release_bees(pos, world_.block(pos.x, pos.y, pos.z), *h, BeeRelease::kEmergency);
}

// BeehiveBlock.updateShape: a fire beside it lets the bees out.
BlockState Game::hive_update_shape(BlockState state, BlockPos pos, BlockState neighbour) {
    const u32 kind = world::block_info_of(neighbour).kind;
    if (kind != block_kind::kFire) return state;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (ref && !(ref->data & kOpaqueBlockEntity))
        if (Hive* h = hive_of(ref->data)) release_bees(pos, state, *h, BeeRelease::kEmergency);
    return state;
}

// ---------------------------------------------------------------------------- the tick

// BeehiveBlockEntity.serverTick: tickOccupants - every bee a tick longer in, and one whose time is up out (with
// nectar it brings the hive honey) - then, one time in two hundred, the hive is heard at work.
void Game::tick_hives() {
    for (usize i = 0; i < hives_.size(); ++i) {
        if (hives_[i].gadget == kNone) continue;
        const u32 gadget = hives_[i].gadget;
        const BlockPos pos{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
        const world::Chunk* chunk = world_.find(pos.x >> 4, pos.z >> 4);
        if (UNLIKELY(!chunk || !chunk->ticking)) continue;  // Level.shouldTickBlocksAt
        if (hives_[i].bees.empty()) continue;               // (an empty hive draws nothing: "if (!stored.isEmpty() && ...)")
        bool changed = false;
        for (usize k = 0; k < hives_[i].bees.size();) {
            Hive::Bee& bee = hives_[i].bees[k];
            const i32 been = bee.ticks;  // BeeData.tick: "return ticksInHive++ > occupant.minTicksInHive"
            bee.ticks = java_add(bee.ticks, 1);
            // (One that would not leave is not read: its time stays up for as long as it is in, and reading its tag
            // to refuse it is an allocation and a parse a bee a tick, in every nest that is loaded.)
            if (been > bee.least && comes_back(bee.type)) {
                nbt::Doc doc;
                const nbt::Tag tag = bee_tag(bee, doc);
                const bool nectar = bool_or(tag, "HasNectar", false);
                const Hive::Bee leaving = bee;
                const BlockState state = world_.block(pos.x, pos.y, pos.z);
                if (release_bee(pos, state, leaving, nectar ? BeeRelease::kHoneyDelivered : BeeRelease::kBeeReleased,
                                hives_[i])) {
                    hives_[i].bees.erase(hives_[i].bees.begin() + static_cast<std::ptrdiff_t>(k));
                    changed = true;
                    continue;
                }
            }
            ++k;
        }
        if (changed) world_.mark_dirty(pos.x, pos.z);
        if (!hives_[i].bees.empty() && random_double() < 0.005)
            play_sound(gen::sound::kBlockBeehiveWork, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y, pos.z + 0.5, 1.0f, 1.0f);
    }
}

// ---------------------------------------------------------------------------- what a click does

// CampfireBlock.isSmokeyPos: a lit campfire in the five blocks below, or under the first of them whose shape meets
// the smoke's post - that shape as it would be where the hive is (vanilla asks it at the hive's place).
bool Game::smoky(BlockPos pos) const {
    for (i32 i = 1; i <= 5; ++i) {
        const BlockState state = world_.block(pos.x, pos.y - i, pos.z);
        if (lit_campfire(state)) return true;
        bool dynamic = false;
        bool meets = false;  // Shapes.joinIsNotEmpty(SHAPE_VIRTUAL_POST: Block.column(4, 0, 16), shape, AND)
        for (const world::Box& b : world::collision_boxes(state, dynamic))
            meets = meets || (b.min[0] < 10.0 / 16 && b.max[0] > 6.0 / 16 && b.min[1] < 1.0 && b.max[1] > 0.0 &&
                              b.min[2] < 10.0 / 16 && b.max[2] > 6.0 / 16);
        if (meets) return lit_campfire(world_.block(pos.x, pos.y - i - 1, pos.z));
    }
    return false;
}

// "state.is(BlockTags.BEEHIVES, ...) && state.getValue(HONEY_LEVEL) >= 5": releaseBeesAndResetHoneyLevel(level, state, pos, null,
// BEE_RELEASED) - what a dispenser with a glass bottle does to a hive (server/items/bottles.cpp). False: it is none, or not full.
bool Game::hive_gives_honey(BlockPos pos) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(state).kind != block_kind::kBeehive || honey_of(state) < kMaxHoney) return false;
    set_block(pos, with_honey(state, 0));
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (ref && !(ref->data & kOpaqueBlockEntity))
        if (Hive* h = hive_of(ref->data)) release_bees(pos, state, *h, BeeRelease::kBeeReleased);
    return true;
}

// ShearsDispenseItemBehavior.tryShearBeehive: a hive full of honey is shorn by a dispenser - heard, its combs out of it, and its
// bees, whatever smoke there is. False: it is none, or not full.
bool Game::shear_hive(BlockPos pos, const ItemStack& tool) {
    const BlockState state = world_.block(pos.x, pos.y, pos.z);
    if (world::block_info_of(state).kind != block_kind::kBeehive || honey_of(state) < kMaxHoney) return false;
    play_sound(gen::sound::kBlockBeehiveShear, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
    std::vector<ItemStack> combs;  // dropHoneycomb
    block_drops(state, pos, tool, true, combs, gen::loot::kHarvestBeehive);
    for (ItemStack& stack : combs) pop_resource(pos, std::move(stack));
    hive_gives_honey(pos);
    game_event(events::kShear, pos);
    return true;
}

// BeehiveBlock.useItemOn: of a hive full of honey, shears take its combs and a glass bottle its honey - and then the
// honey is gone, and the bees come out unless smoke from below calms them.
Game::Used Game::use_hive(u32 pi, BlockPos pos, BlockState state, const ItemStack& held, u32 hand) {
    if (honey_of(state) < kMaxHoney) return Used::kPass;
    Player& p = players_[pi];
    const double px = ents_.x[pi], py = ents_.y[pi], pz = ents_.z[pi];
    if (held.item() == gen::item::kShears) {
        // dropHoneycomb: the HARVEST_BEEHIVE table, each stack popped out of the hive
        std::vector<ItemStack> combs;
        block_drops(state, pos, held, true, combs, gen::loot::kHarvestBeehive);
        for (ItemStack& stack : combs) pop_resource(pos, std::move(stack));
        play_sound(gen::sound::kBlockBeehiveShear, cb::Sound::kSourceBlocks, px, py, pz, 1.0f, 1.0f);
        hurt_and_break(pi, hand, 1);
        game_event(events::kShear, pos, pi);
    } else if (held.item() == gen::item::kGlassBottle) {
        // "itemStack.shrink(1)" - whoever holds it - and the honey into the hand that is empty now, or the inventory,
        // or onto the ground. Its holder's client hears the bottle by itself.
        ItemStack& stack = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        stack.shrink(1);
        play_sound(gen::sound::kItemBottleFill, cb::Sound::kSourceBlocks, px, py, pz, 1.0f, 1.0f, pi);
        ItemStack honey(gen::item::kHoneyBottle, 1);
        if (stack.empty())
            stack = std::move(honey);
        else if (!p.menu.inv.add(-1, honey, p.instabuild()) || !honey.empty())
            drop(pi, std::move(honey), false, true);  // Prediction.PREDICTED
        touch_inventory(pi);
        game_event(events::kFluidPickup, pos, pi);
    } else {
        return Used::kPass;
    }
    // resetHoneyLevel, then - without smoke - emptyAllLivingFromHive (EMERGENCY) of the state it had.
    set_block(pos, with_honey(state, 0));
    if (!smoky(pos)) {
        const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
        if (ref && !(ref->data & kOpaqueBlockEntity))
            if (Hive* h = hive_of(ref->data)) release_bees(pos, state, *h, BeeRelease::kEmergency);
    }
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- broken

// BeehiveBlock.playerWillDestroy: who gets no drop - a creative player, where blocks drop at all - is left the hive
// as an item all the same, if it holds bees or honey: with its components, its bees and its honey, at its corner.
void Game::hive_will_be_destroyed(u32 pi, BlockPos pos, BlockState state) {
    if (!players_[pi].instabuild()) return;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (!ref || (ref->data & kOpaqueBlockEntity)) return;
    const Hive* h = hive_of(ref->data);
    if (!h || (h->bees.empty() && honey_of(state) <= 0)) return;
    ItemStack stack(world::block_info_of(state).item, 1);
    std::vector<u16> types = {static_cast<u16>(comp::kBees)};
    nbt::Doc doc;
    if (const nbt::Tag components = kept_entry(gadgets_[ref->data].keep, "components", doc); components.type == nbt::kCompound)
        for (const nbt::Tag e : components.entries())
            if (const u32 type = item::find_component(nbt::to_utf8(e.name())); type != item::kNoComponent)
                types.push_back(static_cast<u16>(type));
    copy_block_entity_components(stack, pos, types);
    copy_block_state(stack, state, 1);                      // "BlockItemStateProperties.EMPTY.with(HONEY_LEVEL, honeyLevel)"
    spawn_item(std::move(stack), pos.x, pos.y, pos.z, 10);  // setDefaultPickUpDelay
}

// BeehiveBlock.playerDestroy, behind Block's: the bees that were in it out - unless the tool keeps them in, and its
// drop carries them - and its comparators told (Containers.updateNeighboursAfterDestroy).
void Game::hive_destroyed(u32 pi, BlockPos pos, BlockState state, const ItemStack& tool) {
    (void)pi;
    std::vector<Hive::Bee> leaving = std::move(hive_leaving_);
    hive_leaving_.clear();
    if (item::prevents_bee_spawns(tool)) return;
    hive_scratch_ = {};
    hive_scratch_.bees = std::move(leaving);
    for (const Hive::Bee& bee : hive_scratch_.bees) release_bee(pos, state, bee, BeeRelease::kEmergency, hive_scratch_);
    hive_scratch_ = {};
    update_neighbour_for_output_signal(pos, world::block_of(state));
}

// BeehiveBlock.getDrops of an explosion: what TNT, a creeper, a wither or its skull or a minecart of TNT blew up lets
// its bees out first.
void Game::hive_exploded(BlockPos pos, BlockState state, u32 source) {
    if (source == kNone) return;
    const u32 row = ents_.by_slot(source);
    if (row == kNone) return;
    const u32 type = ents_.type[row];
    if (type != entity_type::kTnt && type != entity_type::kCreeper && type != entity_type::kWitherSkull &&
        type != entity_type::kWither && type != entity_type::kTntMinecart)
        return;
    const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
    if (ref && !(ref->data & kOpaqueBlockEntity))
        if (Hive* h = hive_of(ref->data)) release_bees(pos, state, *h, BeeRelease::kEmergency);
}

}  // namespace server
