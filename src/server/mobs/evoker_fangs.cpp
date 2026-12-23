// SPDX-License-Identifier: GPL-3.0-or-later
// What an evoker lets come out of the ground: EvokerFangs (net.minecraft.world.entity.projectile.EvokerFangs, 26.3), each
// function named for the method it follows. It is no projectile, whatever its package says: a row of the entity table that goes
// nowhere, stands in still_grid_ - where whoever looks for what is there finds it - and has its turn among what ticks
// (kMoverFangs). Nothing hurts it (hurtServer: "return false" - Game::hurt), nothing pushes it but a piston or a lid
// (Game::move_entity), and in a second or so it is gone.
//
// How it comes up and shuts is its client's, which event 4 tells to begin; that it is there before is told by nothing.
//
// Whose it is, is looked for in this dimension alone, where vanilla looks through all of them (getEntityInAnyDimension): one that
// went on without its owner bites as one that is nobody's.
#include <vector>

#include "server/game.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr float kDamage = 6.0f;  // dealDamageTo
constexpr u8 kEventSpikes = 4;   // EntityEvent.START_ATTACKING

}  // namespace

// "new EvokerFangs(type, level)": in `slot`, which has its row.
void Game::fangs_made(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    fangs_.make(slot) = {};
    start_ticking(slot, kMoverFangs);
    enter_still_grid(slot, ents_.x[row], ents_.z[row], phys::kFangs.width);
}

// "level.addFreshEntity(new EvokerFangs(level, x, y, z, rotationRadians, warmupDelayTicks, owner))": `yaw` in degrees.
void Game::cast_fangs(double x, double y, double z, float yaw, i32 warmup, u32 owner) {
    if (UNLIKELY(ents_.full())) return;
    const entity::Ref whose = refer_to(owner);  // (before it is made: rows may move)
    load_fangs(summon(entity_type::kEvokerFangs, x, y, z, yaw), {warmup, whose});
}

// tick: "super.tick()" is Entity.baseTick - so no block it stands in does anything to it, and it burns and goes out as anything
// does, which costs it nothing.
void Game::tick_fangs(u32 slot, u32 row) {
    {
        phys::Motion m = motion_of(row);
        phys::World w = phys_world();
        phys::Body& body = movers_[slot].body;
        const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
        if (UNLIKELY(phys::still_tick(w, phys::kFangs, m, body) == phys::Fate::kGone)) return remove_entity(slot);
        took_fire(row, body, began, false);
    }
    const entity::Handle self = ents_.handle(row);
    const u8 does = fangs::tick(*fangs_.find(slot));
    if (LIKELY(does == 0)) return;
    if (does & fangs::kBites) {
        fangs_bite(slot);
        if ((row = ents_.resolve(self)) == kNone) return;
    }
    if (does & fangs::kComesOut) entity_event(row, kEventSpikes);
    if (does & fangs::kGone) remove_entity(slot);  // discard
}

// "for (LivingEntity entity : level.getEntitiesOfClass(LivingEntity.class, getBoundingBox().inflate(0.2, 0.0, 0.2)))
// dealDamageTo(entity)". Nobody that is dead, that nothing hurts, or that is of its owner's side - and what its owner's weapon
// does to who is hit, it does.
void Game::fangs_bite(u32 slot) {
    std::vector<entity::Handle> bitten;  // (twenty-two ticks of its life, and one bite)
    living_in(world::inflated(box_of(ents_.by_slot(slot)), 0.2, 0.0, 0.2), bitten);
    const entity::Handle self = ents_.handle(ents_.by_slot(slot));
    for (const entity::Handle h : bitten) {
        const u32 row = ents_.resolve(h);
        if (row == kNone || !alive(row)) continue;
        if (ents_.resolve(self) == kNone) return;
        u32 owner = referred(fangs_.find(slot)->owner);  // getOwner: a LivingEntity
        if (owner != kNone && !living(owner)) owner = kNone;
        // "entity.isInvulnerable()": for good, or for a while yet
        const entity::Cold* c = ents_.cold(row);
        if (row == owner || (c && ((c->bits & entity::cold::kInvulnerable) || safe_for(row) > 0))) continue;
        if (owner == kNone) {
            hurt(row, entity::damage_of(dmg::kMagic), kDamage);
            continue;
        }
        if (allied(owner, row)) continue;
        // "damageSources().indirectMagic(this, currentOwner)"
        entity::DamageSource source = entity::damage_of(dmg::kIndirectMagic);
        source.direct = slot;
        source.cause = ents_.slot[owner];
        if (!hurt(row, source, kDamage)) continue;
        // EnchantmentHelper.doPostAttackEffects: with what the one behind it holds (getWeaponItem)
        const u32 by = ents_.by_slot(source.cause);
        if (by == kNone) continue;
        const ItemStack weapon = equipment(by, item::equip::kMainhand);
        post_attack_effects(h, source, &weapon);
    }
}

// ---------------------------------------------------------------------------- what is kept of one

// readAdditionalSaveData: "warmupDelayTicks = input.getIntOr("Warmup", 0); owner = EntityReference.read(input, "Owner")". How
// much of its life is left, nobody keeps: one that comes back begins it anew, and says so again.
Game::FangsTag Game::read_fangs_tag(nbt::Tag tag) {
    FangsTag out;
    out.warmup = int_or(tag, "Warmup", 0);
    out.owner.some = uuid_of(tag.get("Owner"), out.owner.id);
    return out;
}

void Game::load_fangs(u32 slot, const FangsTag& tag) {
    if (Fangs* f = fangs_.find(slot)) f->warmup = tag.warmup, f->owner = tag.owner;
}

void Game::write_fangs_tag(u32 row, nbt::Writer& w) const {
    if (LIKELY(ents_.type[row] != entity_type::kEvokerFangs)) return;
    const Fangs* f = fangs_.find(ents_.slot[row]);
    if (!f) return;
    w.put_int("Warmup", f->warmup);
    if (f->owner.some) put_uuid(w, "Owner", f->owner.id);
}

}  // namespace server
