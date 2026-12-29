// SPDX-License-Identifier: GPL-3.0-or-later
// What enchanted boots do where whoever wears them goes: frost walker's ice, soul speed.
//
// From the 26.3 jar: LivingEntity (baseTick, onChangedBlock, checkFallDamage, collectEquipmentChanges,
// activeLocationDependentEnchantments), ServerPlayer (onChangedBlock, setGameMode), EnchantmentHelper (tickEffects,
// runLocationChangedEffects, stopLocationBasedEffects), Enchantment.runLocationChangedEffects, and the effects themselves:
// ReplaceDisk, EnchantmentAttributeEffect, ChangeItemDamage, SpawnParticlesEffect, PlaySoundEffect. Which enchantment does which,
// and how much, are the rows of tools/mcgen/gen_boots.py; what each asks before is written there from the jar and held to it, and
// is the code below.
//
// LOCATION_CHANGED is run when the block its feet are in is another than with the tick before, when it comes down from a fall,
// however short, and as it puts the boots on; TICK with every tick. Of what an enchantment does to its wearer's attributes there
// is a state: it is at work, or it is not (activeLocationDependentEnchantments: Mover::quick), by which it comes and goes once.
//
// All of it for whoever lives, has a tick here (Mover) and wears something of the sort at its feet: nobody else is asked more
// than whether Mover::boots is nought. Who rides something is laid no ice and is not quickened. Left out: what nothing here ticks
// (a mannequin) has no such tick either.
#include <algorithm>
#include <utility>

#include "item/combat.hpp"
#include "item/tool.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace combat = proto::gen::combat;
namespace gp = proto::gen::physics;
namespace shared_flag = entity::shared_flag;

namespace {

std::string quick_id(const combat::QuickenGives& g) {  // EnchantmentAttributeEffect.idForSlot: "id.withSuffix("/" + slot name)"
    return std::string(g.id) + "/feet";
}

bool quick_ground(BlockState s) {
    const u32 block = world::block_of(s);
    return (combat::kQuickGround[block >> 6] >> (block & 63)) & 1;
}

}  // namespace

// The stack at its feet is `now`, and - `changed` - it was another before (collectEquipmentChanges).
void Game::boots_changed(u32 row, const ItemStack& now, bool changed) {
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size()) return;
    if (UNLIKELY(movers_[slot].boots & Mover::kBootsAsLeft) && changed) {
        movers_[slot].boots &= static_cast<u8>(~Mover::kBootsAsLeft);
        const auto left = std::ranges::find(boots_left_, ents_.handle(row), &std::pair<entity::Handle, ItemStack>::first);
        const bool that = left != boots_left_.end() && item::matches(left->second, now);
        if (left != boots_left_.end()) boots_left_.erase(left);
        if (that) return;
    }
    // "stopLocationBasedEffects(previous, slot, attributes)"
    if (changed && UNLIKELY(movers_[slot].quick)) stop_boots(row);
    Mover& mv = movers_[slot];
    if (LIKELY(!item::acts_where_it_goes(now))) {
        mv.boots = 0;
        return;
    }
    mv.boots |= Mover::kBootsWorn;
    // "if (!current.isEmpty() && !current.isBroken()) ... EnchantmentHelper.runLocationChangedEffects(serverLevel, current, this,
    // slot)": not in here, where whoever changed its equipment may hold on to what a new block moves. A player's is run by its
    // tick (show_equipment), anybody else's with its next, which is when vanilla sees that a mob wears something else.
    if (changed && !item::broken(now)) {
        mv.boots |= Mover::kBootsFresh;
        wake(slot);
    }
}

// EnchantmentHelper.stopLocationBasedEffects(entity): what is at work of it is no more (onDeactivated).
void Game::stop_boots(u32 row) {
    if (Enchants::walks(*this)) return Enchants::stop(*this, row);
    Mover& mv = movers_[ents_.slot[row]];
    for (u32 q = 0; q < combat::kQuickensCount; ++q)
        if (mv.quick >> q & 1) quicken(row, combat::kQuickens[q], 0);
    mv.quick = 0;
}

// EnchantmentAttributeEffect.onChangedBlock (addTransientAttributeModifiers) and, of a level of nought, onDeactivated
// (removeAttributeModifiers): "instance.removeModifier(modifier.id()); instance.addTransientModifier(modifier)".
void Game::quicken(u32 row, const combat::Quicken& q, u32 level) {
    for (u32 i = q.first; i < q.first + u32{q.count}; ++i) {
        const combat::QuickenGives& g = combat::kQuickenGives[i];
        change_attribute(row, g.attribute, [&](entity::Attributes& at, u32 s) {
            if (!at.has(s, g.attribute)) return;
            const std::string id = quick_id(g);
            at.remove_modifier(s, g.attribute, id);
            if (level != 0)
                at.add_modifier(s, g.attribute,
                                entity::make_modifier(
                                    id, static_cast<double>(item::level_value(g.amount, static_cast<i32>(level))), g.operation),
                                false);
        });
    }
}

// Entity.onGround, as its last move left it. (A player's: its client's word, or its own travel's here since.)
bool Game::stands_on_ground(u32 row) const {
    return row < players_.size() ? players_[row].own.on_ground : movers_[ents_.slot[row]].body.on_ground;
}

// EntityPredicate `movement_affected_by`: the block at getBlockPosBelowThatAffectsMyMovement is one of those.
bool Game::on_quick_ground(u32 row) {
    return quick_ground(phys::block_that_affects(phys_world(), motion_of(row), movers_[ents_.slot[row]].body));
}

// LivingEntity.baseTick, of whoever wears such boots: "EnchantmentHelper.tickEffects(serverLevel, this)" at its head, and near
// its end, of who is alive, "if (!Objects.equal(lastPos, pos)) { lastPos = pos; onChangedBlock(level, pos); }". (Nothing between
// the two - its fire, its breath, the wall about its head - says anything to either.) Its row may be another behind it, or none.
void Game::tick_boots(u32 row) {
    if (Enchants::walks(*this)) return Enchants::tick(*this, row);
    const u32 slot = ents_.slot[row];
    walk_effects(row);
    Mover& mv = movers_[slot];
    const BlockPos at{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    const bool moved = mv.boots_at[0] != at.x || mv.boots_at[1] != at.y || mv.boots_at[2] != at.z;
    if (LIKELY(!moved && !(mv.boots & Mover::kBootsFresh))) return;
    if (!(mv.boots & Mover::kBootsFresh)) {
        if (dead_or_dying(row)) return;  // "if (isAlive() && ...)"
        mv.boots_at[0] = at.x, mv.boots_at[1] = at.y, mv.boots_at[2] = at.z;
        if (row < players_.size() && players_[row].spectator()) return;  // ServerPlayer.onChangedBlock: "if (!isSpectator())"
    }
    run_boots(row);
}

// EnchantmentHelper.runLocationChangedEffects(level, entity), of the stack at its feet - the one slot such an enchantment is for.
// Its row may be another behind it, or none: ice takes the place of water, and what follows of that is the world's.
void Game::run_boots(u32 row) {
    if (Enchants::walks(*this)) return Enchants::run(*this, row);
    const u32 slot = ents_.slot[row];
    const bool fresh = (movers_[slot].boots & Mover::kBootsFresh) && row >= players_.size();
    const ItemStack put_on = UNLIKELY(fresh) ? equipment(row, item::equip::kFeet) : ItemStack();
    if (Mover& mv = movers_[slot]; mv.boots & Mover::kBootsFresh) {  // (just put on, where its base tick has just looked)
        mv.boots &= static_cast<u8>(~Mover::kBootsFresh);
        mv.boots_at[0] = floor_int(ents_.x[row]), mv.boots_at[1] = floor_int(ents_.y[row]),
        mv.boots_at[2] = floor_int(ents_.z[row]);
    }
    const auto level_of = [&](u32 enchantment) {
        const ItemStack& worn = equipment(row, item::equip::kFeet);
        return worn.empty() ? 0u : worn.enchantment_level(enchantment);
    };
    // "vehicle {}", inverted: of the disk and of what quickens - the wear asks nothing of it.
    const bool rides = UNLIKELY(ents_.mounted(row)) && is_passenger(row);
    for (const combat::Disk& disk : combat::kDisks) {
        const u32 level = level_of(disk.enchantment);
        if (level == 0 || rides || !stands_on_ground(row)) continue;
        lay_disk(row,
                 static_cast<i32>(std::clamp(item::level_value(disk.radius, static_cast<i32>(level)), disk.least, disk.most)),
                 disk.offset, static_cast<BlockState>(disk.state), disk.event);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    // "is_flying": LivingEntity.isFallFlying, or a player's abilities.
    const bool flies =
        ((ents_.shared_flags[row] >> shared_flag::kFallFlying) & 1) || (row < players_.size() && players_[row].flying);
    for (u32 q = 0; q < combat::kQuickensCount; ++q) {
        const u32 level = level_of(combat::kQuickens[q].enchantment);
        if (level == 0) continue;
        // It comes where the block under it is one of those, and stays for as long as it is that or it is in the air: a jump over
        // the edge of the soul sand is as far as its first step was fast.
        const bool was = movers_[slot].quick >> q & 1;
        const bool is = !rides && !flies && (on_quick_ground(row) || (was && !stands_on_ground(row)));
        if (is == was) continue;
        quicken(row, combat::kQuickens[q], is ? level : 0);
        movers_[slot].quick ^= static_cast<u8>(1u << q);
    }
    for (const combat::WalkWear& w : combat::kWalkWears) {
        const u32 level = level_of(w.enchantment);
        // "random_chance" first: drawn wherever it is
        if (level == 0 || !(random_float() < item::level_value(w.chance, static_cast<i32>(level)))) continue;
        if (stands_on_ground(row) && on_quick_ground(row))
            wear(row, item::equip::kFeet, java_int(static_cast<double>(item::level_value(w.amount, static_cast<i32>(level)))));
    }
    // LivingEntity.detectEquipmentUpdates runs what new boots do, and then has "newItem.copy()" for the last it has seen: as worn
    // as they are by that. So a pair that wore as it was put on - or as it was seen to have worn, by a step - runs nothing a
    // second time. (A player's: Game::show_equipment. One that broke is gone, which is another thing to see.)
    if (LIKELY(!fresh)) return;
    if (const ItemStack& now = equipment(row, item::equip::kFeet); !now.empty() && !item::matches(put_on, now)) {
        movers_[slot].boots |= Mover::kBootsAsLeft;
        boots_left_.emplace_back(ents_.handle(row), now);
    }
}

// ReplaceDisk.apply: "for (BlockPos pos : BlockPos.betweenClosed(centerBlock.offset(-dist, 0, -dist), centerBlock.offset(dist,
// Math.min(height - 1, 0), dist)))" - one layer, its height being 1 -, what is nearer than the radius to where it stands,
// sideways. Under a mob nothing freezes while mobs may not grief ("entity instanceof Mob && !MOB_GRIEFING"). (An enchantment's
// level is 255 at the most, and the radius sixteen: some eight hundred blocks, of a stack that a command made.)
void Game::lay_disk(u32 row, i32 reach, const signed char (&offset)[3], BlockState state, u32 event) {
    if (spared_by_rule(row)) return;
    const double x = ents_.x[row], z = ents_.z[row];
    const BlockPos centre{floor_int(x) + offset[0], floor_int(ents_.y[row]) + offset[1], floor_int(z) + offset[2]};
    const u32 slot = ents_.slot[row];
    for (i32 dz = -reach; dz <= reach; ++dz) {
        for (i32 dx = -reach; dx <= reach; ++dx) {
            const BlockPos pos{centre.x + dx, centre.y, centre.z + dz};
            const double ox = static_cast<double>(pos.x) + 0.5 - x, oz = static_cast<double>(pos.z) + 0.5 - z;  // distToCenterSqr
            if (ox * ox + oz * oz >= static_cast<double>(reach * reach) || !freezes_over(pos)) continue;
            if (!set_block(pos, state)) continue;
            game_event(event, pos, ents_.by_slot(slot));
        }
    }
}

// Its predicate (gen_boots.ICED): water, a source and in no other block, with air over it, where nobody is who blocks building
// (`unobstructed`: Level.isUnobstructed of a whole block).
bool Game::freezes_over(BlockPos pos) const {
    if (world_.block(pos.x, pos.y, pos.z) != static_cast<BlockState>(gen::block::kWater)) return false;
    if (!world::is(world_.block(pos.x, pos.y + 1, pos.z), gen::combat::kIcedUnder)) return false;
    static constexpr world::Box kWhole[1] = {{{0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}}};
    const double origin[3] = {static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z)};
    return !anybody_in(kWhole, origin);
}

// EnchantmentHelper.tickEffects: the souls that rise behind who walks on them, and what is heard of them.
void Game::walk_effects(u32 row) {
    const ItemStack& worn = equipment(row, item::equip::kFeet);
    const i32 ticks = tick_count(row);
    // "is_flying" false, "is_on_ground" true, `horizontal_speed` - of Entity.getKnownMovement, twenty times over: what a player's
    // client last moved it by -, `movement_affected_by`, `periodic_tick`: the cheap ones first, for none of them draws.
    const bool player = row < players_.size();
    const std::array<double, 3> goes = known_movement(row);
    const auto walks = [&](u32 enchantment, i32 every, double least) {
        if (ticks % every != 0 || worn.enchantment_level(enchantment) == 0 || !stands_on_ground(row)) return false;
        const double x = goes[0] * 20.0, z = goes[2] * 20.0;
        if (!(x * x + z * z >= least * least)) return false;
        if (((ents_.shared_flags[row] >> shared_flag::kFallFlying) & 1) || (player && players_[row].flying)) return false;
        return on_quick_ground(row);
    };
    for (const combat::WalkParticle& p : combat::kWalkParticles) {
        if (!walks(p.enchantment, p.every, p.speed_min)) continue;
        // `in_bounding_box`: "center + (random.nextDouble() - 0.5) * bbSpan", x and then z; `entity_position`: its feet.
        const double wide = static_cast<double>(size_of(row).width);
        const double x = ents_.x[row] + (random_double() - 0.5) * wide;
        const double z = ents_.z[row] + (random_double() - 0.5) * wide;
        const double scale = static_cast<double>(p.movement_scale);
        send_particles(p.particle, x, ents_.y[row] + static_cast<double>(p.up), z, 0, goes[0] * scale,
                       static_cast<double>(p.rises), goes[2] * scale, static_cast<double>(p.speed));
    }
    for (const combat::WalkSound& s : combat::kWalkSounds) {
        // (Its "random_chance" comes first in vanilla: a draw a tick, which nobody can tell from none.)
        if (!walks(s.enchantment, s.every, s.speed_min) || !(random_float() < s.chance) || silent(row)) continue;
        play_sound(s.sound, sound_source(row), ents_.x[row], ents_.y[row], ents_.z[row], s.volume,
                   s.pitch_min + random_float() * (s.pitch_max - s.pitch_min));
    }
}

}  // namespace server
