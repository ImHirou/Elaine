// SPDX-License-Identifier: GPL-3.0-or-later
// The crystals of the end: EndCrystal, and the item that puts one down (EndCrystalItem).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   EndCrystal (tick, hurtServer, kill, onDestroyedBy, setBeamTarget, setShowBottom, what it saves), EndCrystalItem.useOn
//
// A crystal is a row of the entity table that goes nowhere by itself and falls through nothing: it stands in still_grid_, where
// whoever looks for what may be hit finds it. What moves it is a piston, a lid, a teleport (Game::move_entity). It has its turn
// among what ticks (kMoverCrystal) for the fire it keeps alight, a portal it stands in, and a cactus. What it shows - where its
// beam goes, whether it has its slab - is in two columns of the table (entity::crystal). It is made in five ways, all of which
// end in crystal_made: by the fight (spawn_crystal), put down with the item, summoned, out of a chunk that comes back - and out
// of the tags generation left on the spikes (server/mobs/structure_mobs.cpp).
//
// What is NOT here: `time`, which its client counts for itself.
#include "server/game.hpp"
#include "server/records/scores.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace gp = proto::gen::physics;

namespace {

constexpr float kExplosionPower = 6.0f;  // "level.explode(this, damageSource, null, getX(), getY(), getZ(), 6.0f, false, BLOCK)"

using phys::kCrystal;

}  // namespace

// ---------------------------------------------------------------------------- made

// A crystal has been made in `slot`: its place among those that stand still, and its turn among those that tick.
void Game::crystal_made(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    start_ticking(slot, kMoverCrystal);
    enter_still_grid(slot, ents_.x[row], ents_.z[row], kCrystal.width);
}

u32 Game::spawn_crystal(double x, double y, double z, float yaw, bool show_bottom, const BlockPos* beam, bool invulnerable) {
    if (UNLIKELY(ents_.full())) return kNone;
    const u32 row = ents_.by_slot(summon(entity_type::kEndCrystal, x, y, z, yaw));
    ents_.set_crystal_bottom(row, show_bottom);
    set_beam_target(row, beam);
    if (invulnerable) set_crystal_invulnerable(row, true);
    return row;
}

// EndCrystal.setBeamTarget: null for none.
void Game::set_beam_target(u32 row, const BlockPos* beam) {
    ents_.set_crystal_beam(row, beam != nullptr, beam ? static_cast<u64>(pack_block_pos(beam->x, beam->y, beam->z)) : 0);
}

// Entity.setPermanentlyInvulnerable
void Game::set_crystal_invulnerable(u32 row, bool on) {
    const entity::Cold* had = ents_.cold(row);
    if (((had ? had->bits : 0) & entity::cold::kInvulnerable) == (on ? entity::cold::kInvulnerable : 0)) return;
    ents_.make_cold(row).bits ^= entity::cold::kInvulnerable;
}

// Level.getEntitiesOfClass(EndCrystal.class, box), as rows: good until anything is made or removed.
void Game::crystals_in(const world::Aabb& box, std::vector<u32>& rows) const {
    rows.clear();
    if (type_count(entity_type::kEndCrystal) == 0) return;
    const double reach = static_cast<double>(kCrystal.width / 2.0f);
    still_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                         push_cell_of(box.max[2] + reach), [&](u32 slot) {
                             const u32 row = ents_.by_slot(slot);
                             if (ents_.type[row] != entity_type::kEndCrystal || out_of_search(ents_.y[row], box.max[1])) return;
                             if (world::intersects(box_of(row), box)) rows.push_back(row);
                         });
}

// ---------------------------------------------------------------------------- its tick

// EndCrystal.tick: what the blocks it stands in do to it (applyEffectsFromBlocks), a portal it is in (handlePortal) - and
// where there is a fight with a dragon, a fire where its feet are, whenever there is nothing. That is asked last and of whatever
// has become of the crystal: "isRemoved" stops none of it, so one that a cactus blew up, or that is through a portal, leaves a
// fire where it stood.
void Game::tick_crystal(u32 slot, u32 row) {
    const entity::Handle self = ents_.handle(row);
    const BlockPos feet{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
    phys::Body& body = movers_[slot].body;
    {
        phys::Motion m = motion_of(row);
        phys::World w = phys_world();
        const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
        phys::apply_effects_from_blocks(w, kCrystal, m, body, from);
        // Of all a block may do to what is in it a crystal minds one thing, a cactus: fire and lava it withstands (fireImmune),
        // it does not freeze, and it goes nowhere that a web could keep it from.
        const bool pricked = (std::exchange(body.hurts, u8{0}) & phys::kHurtCactus) != 0;
        body.fire_hurts = 0, body.soul_fire = 0, body.lava_hurts = 0, body.freezes = 0;
        body.ignited = body.extinguished = false, body.melted = 0;
        if (UNLIKELY(pricked)) hurt(row, entity::damage_of(dmg::kCactus), 1.0f);
    }
    if (ents_.resolve(self) != kNone && UNLIKELY(movers_[slot].body.told)) entities_told(slot);
    if (ents_.resolve(self) != kNone && UNLIKELY(!in_portal_.empty())) {
        // (One that waits for where a gateway of this end leads is there by now, in vanilla: its fire waits as well.)
        if (by_portal(slot, false) && ents_.resolve(self) != kNone) return;
    }
    if (!has_dragon_fight()) return;
    if (UNLIKELY(world::is_air(state_for_client(feet)))) set_block(feet, fire_state(feet));
}

// ---------------------------------------------------------------------------- its end

// EndCrystal.hurtServer: whatever hurts it, and however little, is the end of it - but the dragon. It blows up, on the account
// of whoever is behind it, unless a blast did it: then it is only gone. (The blast comes first here and the crystal goes
// behind it, as with a TNT: who is hurt is told what blew up, and that has to be there still. It is no part of its own blast
// either way - and of no team any more, as it is removed by then: it spares nobody.)
bool Game::hurt_crystal(u32 row, const DamageSource& source) {
    if (invulnerable_to_base(row, source)) return false;
    const u32 by = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
    if (by != kNone && ents_.type[by] == entity_type::kEnderDragon) return false;  // "source.getEntity() instanceof EnderDragon"
    const u32 slot = ents_.slot[row];
    const entity::Handle self = ents_.handle(row);
    const Uuid id = ents_.uuid[row];
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    Scores::gone(*this, row);
    if (!source.is(dmg::kTagIsExplosion)) {
        // "source.getEntity() != null ? damageSources().explosion(this, source.getEntity()) : null"
        Blast blast = tnt_blast();
        blast.interaction = Blast::kBlock;
        if (by != kNone) blast.cause = source.cause;
        explode(x, y, z, kExplosionPower, slot, &blast);
    }
    if (ents_.resolve(self) != kNone) remove_entity(slot);  // remove(KILLED)
    crystal_destroyed(self, id, {floor_int(x), floor_int(y), floor_int(z)}, source);
    return true;
}

// EndCrystal.kill (/kill): no blast; and the fight is told while the crystal is still there, and counts it still ("onDestroyedBy(
// level, damageSources().generic()); super.kill(level)").
void Game::kill_crystal(u32 row) {
    const entity::Handle self = ents_.handle(row);
    crystal_destroyed(self, ents_.uuid[row], {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])},
                      entity::damage_of(dmg::kGeneric));
    if (const u32 now = ents_.resolve(self); now != kNone) kill_entity(now, kNone);
}

// ---------------------------------------------------------------------------- the item

// EndCrystalItem.useOn: on obsidian or bedrock, with nothing in the block over it and nobody in the two over it - a crystal
// without its slab, in the middle of the block; and in the end's fight the dragon is called back if that makes four about the
// way home.
Game::Used Game::use_end_crystal(u32 pi, const sb::UseItemOn& u) {
    const BlockPos pos = u.pos, above{pos.x, pos.y + 1, pos.z};
    const u32 on = world::block_of(state_for_client(pos));
    if (on != world::block_of(static_cast<world::BlockState>(gen::block::kObsidian)) &&
        on != world::block_of(static_cast<world::BlockState>(gen::block::kBedrock)))
        return Used::kFail;
    if (!world::is_air(state_for_client(above))) return Used::kFail;  // Level.isEmptyBlock
    const double x = above.x, y = above.y, z = above.z;
    // "level.getEntities(null, new AABB(...))": anybody at all, and any part of a dragon
    std::vector<u32> rows;
    const world::Aabb over{{x, y, z}, {x + 1.0, y + 2.0, z + 1.0}};
    entities_in(over, rows);
    parts_in(over, [&](u32 dragon, u32) { rows.push_back(dragon); });
    if (!rows.empty() || UNLIKELY(ents_.full())) return Used::kFail;
    spawn_crystal(x + 0.5, y, z + 0.5, 0.0f, false, nullptr, false);
    game_event(events::kEntityPlace, above, pi);
    try_respawn_dragon();
    // ("context.getItemInHand().shrink(1)" - and ServerPlayerGameMode.useItemOn puts the count back for who has no end of them.)
    consume(pi, u.hand);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- its tag

// EndCrystal.addAdditionalSaveData: "output.storeNullable("beam_target", BlockPos.CODEC, getBeamTarget());
// output.putBoolean("ShowBottom", showsBottom())".
void Game::write_crystal_tag(u32 row, nbt::Writer& w) const {
    if (ents_.type[row] != entity_type::kEndCrystal) return;
    if (u64 packed; ents_.crystal_beam(row, packed)) {
        const BlockPos at = unpack_block_pos(static_cast<i64>(packed));
        const i32 beam[3] = {at.x, at.y, at.z};
        w.put_int_array("beam_target", beam);
    }
    w.put_byte("ShowBottom", ents_.crystal_bottom(row));
}

}  // namespace server
