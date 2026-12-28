// SPDX-License-Identifier: GPL-3.0-or-later
// What a wither shoots (net.minecraft.world.entity.projectile.hurtingprojectile.WitherSkull, 26.4): a Shot that flies by
// Game::tick_fireball (server/mobs/mob_blaze.cpp) - a blue one, which is `dangerous`, slower (phys::kBlueSkull) -, hurts whom it
// hits, and blows up: a blue one's blast hardly a block resists (world::BlastRule::kBlueSkull).
#include <cmath>

#include "server/mobs/goals.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server {

using namespace proto;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace flag = entity::flag;
namespace fx = proto::gen::effect;

namespace {

// Vec3.normalize: nothing, of what is under 1.0E-5F long.
void normalize(double v[3]) {
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (u32 a = 0; a < 3; ++a) v[a] = length < 9.999999747378752E-6 ? 0.0 : v[a] / length;
}

}  // namespace

// "new WitherSkull(level, this, direction.normalize()); setOwner(this); if (dangerous) setDangerous(true); setPos(hx, hy, hz);
// addFreshEntity": turned as who shoots it is, going the way it was shot at a tenth of a block a tick
// (AbstractHurtingProjectile.assignDirectionalMovement: "direction.normalize().scale(accelerationPower)").
void Game::shoot_wither_skull(MobTick& t, const double from[3], const double direction[3], bool dangerous) {
    if (UNLIKELY(ents_.full())) return;
    double v[3] = {direction[0], direction[1], direction[2]};
    normalize(v);
    normalize(v);
    for (double& a : v) a = a * 0.1;
    // Entity.setRot: "setYRot(yRot % 360.0f); setXRot(xRot % 360.0f)"
    const float yaw = std::fmod(t.self.yaw, 360.0f), pitch = phys::clamp_pitch(std::fmod(t.self.pitch, 360.0f));
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_shot(entity_type::kWitherSkull, uuid, from[0], from[1], from[2], v, yaw, pitch, {}, t.row);
    const u32 row = ents_.by_slot(slot);
    ents_.flags[row] |= flag::kNeedsSync;
    ents_.set_dangerous(row, dangerous);
    t.row = ents_.by_slot(t.slot);
}

// WitherSkull.onHitEntity: of one whose owner lives, eight points by that one - who mends by five of a hit that kills, and what a
// hit that does not sets off is set off (EnchantmentHelper.doPostAttackEffects) -, else five of magic; and what it hurt withers,
// on normal for ten seconds and on hard for forty. Then (onHit), of whatever it hit: explode().
void Game::wither_skull_hit(u32 slot, entity::Handle victim, const double at[3], const world::ClipHit* block) {
    if (const u32 hit = ents_.resolve(victim); hit != kNone) {
        const u32 owner = shot_owner(slot), part = shots_[slot].met_part;
        const bool owned = owner != kNone && living(owner);
        const u32 by = owned ? ents_.slot[owner] : slot;  // getEffectSource (a wither's: the wither)
        entity::DamageSource source;
        source.type = owned ? dmg::kWitherSkull : dmg::kMagic;
        if (owned) source.direct = slot, source.cause = by;
        const bool was_hurt = hurt_part(hit, part, source, owned ? 8.0f : 5.0f);
        // "entity.isAlive()": of what does not live - a boat - that it is still there; a part of a dragon always is.
        const u32 now = ents_.resolve(victim);
        if (was_hurt && owned) {
            if (part != kNone || (now != kNone && alive(now))) {
                post_attack_effects(victim, source, nullptr, 0, part);
            } else if (const u32 mends = ents_.by_slot(by); mends != kNone) {
                heal(mends, 5.0f);
            }
        }
        const i32 seconds = difficulty_ == Difficulty::kNormal ? 10 : difficulty_ == Difficulty::kHard ? 40 : 0;
        if (const u32 withers = ents_.resolve(victim);
            was_hurt && seconds > 0 && part == kNone && withers != kNone && living(withers))
            add_effect(withers, entity::Effect{20 * seconds, static_cast<u8>(fx::kWither), 1}, by);
    }
    if (!is_shot(slot)) return;
    if (block)
        shot_landed_in(slot, {block->x, block->y, block->z});
    else
        shot_landed(slot, shot_source(slot), at[0], at[1], at[2]);
    if (is_shot(slot)) wither_skull_explodes(slot);
}

// WitherSkull.explode: "level().explode(this, getX(), getY(), getZ(), 1.0f, false, ExplosionInteraction.MOB); discard()".
void Game::wither_skull_explodes(u32 slot) {
    const u32 row = ents_.by_slot(slot);
    Blast blast = tnt_blast();
    blast.interaction = Blast::kMob;
    blast.blue_skull = ents_.dangerous(row);
    // Explosion.getIndirectSourceEntity: "projectile.getOwner() instanceof LivingEntity"
    if (const u32 owner = shot_owner(slot); owner != kNone && living(owner)) blast.cause = ents_.slot[owner];
    explode(ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, slot, &blast);
    if (is_shot(slot)) remove_shot(slot);
}

}  // namespace server
