// SPDX-License-Identifier: GPL-3.0-or-later
// Clouds of an effect - what a lingering potion leaves, a creeper with effects, the breath of a dragon - and the dragon's
// fireball, which leaves one. Ports of (26.3):
//   AreaEffectCloud: serverTick, setRadius, updateParticle, getDimensions, its tag (the particles are its client's)
//   Creeper.spawnLingeringCloud (Game::explode_creeper asks for it: creeper_cloud)
//   DragonFireball.onHit, its constructor. How it flies is every fireball's: Game::tick_fireball, server/mobs/mob_blaze.cpp
//
// A cloud is a row of the entity table with what is shown of it - how wide it is, whether it waits, its particle - and a
// Cloud (clouds_) with the rest. It goes nowhere, and has its turn among the entities that tick. What its potion gives is read
// once, when it is set, and not with every fifth tick.
//
// Where this differs from vanilla: whom a cloud reaches first - which matters to one that shrinks by whom it reaches, and to
// the fireball, whose cloud is about the first it finds within four blocks - goes by the cells of a grid and not by the sections
// of a chunk (Game::living_in). A radius that is no number is none: the cloud is gone, where vanilla's would stay for ever.
// A current gives it no velocity (phys::kCloud). There is an end to what potions and clouds give in a tick (Game::may_give).
#include <algorithm>
#include <cmath>
#include <iterator>

#include "item/codec.hpp"
#include "server/game.hpp"
#include "server/records/scores.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace gp = proto::gen::physics;

namespace {

constexpr i32 kInfinite = -1;                               // AreaEffectCloud.INFINITE_DURATION
constexpr float kMaxRadius = 32.0f, kMinimalRadius = 0.5f;  // MAX_RADIUS, MINIMAL_RADIUS
constexpr i32 kBetweenApplications = 5;                     // TIME_BETWEEN_APPLICATIONS
constexpr u32 kEventFireballSplash = 2006;                  // LevelEvent.PARTICLES_DRAGON_FIREBALL_SPLASH
constexpr double kFireballRange = 4.0;                      // DragonFireball.SPLASH_RANGE

// setRadius: "Mth.clamp(radius, 0.0f, 32.0f)" - of what is no number: nought.
float held_radius(float radius) { return radius > 0.0f ? std::min(radius, kMaxRadius) : 0.0f; }

}  // namespace

// ---------------------------------------------------------------------------- made and gone

// "new AreaEffectCloud(level, x, y, z)" and Level.addFreshEntity: as its class makes one. Returns its slot.
u32 Game::add_cloud(Uuid uuid, double x, double y, double z, float yaw, float pitch) {
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(entity_type::kAreaEffectCloud, false, uuid, x, y, z, yaw, pitch, moved);
    const u32 slot = ents_.slot[row];
    ents_.make_cold(row);  // (what has one is asked for its own size: has_own_size)
    ents_.fuse[row] = std::bit_cast<i32>(entity::Store::kCloudRadius);
    if (slot >= cloud_of_slot_.size()) cloud_of_slot_.resize(std::max<usize>(ents_.slot_count(), slot + 1), kNone);
    cloud_of_slot_[slot] = static_cast<u32>(clouds_.size());
    clouds_.emplace_back().slot = slot;
    start_ticking(slot, gp::kMoverCloud);
    return slot;
}

// Entity.discard.
void Game::remove_cloud(u32 slot, bool told) {
    if (!told) Scores::gone(*this, ents_.by_slot(slot));
    unride(ents_.by_slot(slot));
    DCHECK(is_cloud(slot));
    const u32 at = cloud_of_slot_[slot];
    if (at + 1 != clouds_.size()) {
        clouds_[at] = std::move(clouds_.back());
        cloud_of_slot_[clouds_[at].slot] = at;
    }
    clouds_.pop_back();
    cloud_of_slot_[slot] = kNone;
    stop_ticking(slot);
    entity::Store::Moves moved;
    tracker_.despawn(ents_.by_slot(slot), out_.data(), moved);
}

// setPotionContents, setCustomParticle, setPotionDurationScale: what it gives from now on
// ("potionContents.forEachEffect(allEffects::add, potionDurationScale)": each for its time by the scale), and the particle it is
// made of - the one it was given, or else the swirl in the colour of its potion
// ("ColorParticleOption.create(DEFAULT_PARTICLE.getType(), ARGB.opaque(potionContents.getColor()))").
void Game::cloud_contents(Cloud& c) {
    c.gives.clear();
    c.effects = 0;
    std::vector<item::EffectInstance> given;
    item::potion_effects(c.potion, given);
    for (const item::EffectInstance& i : given) {
        c.gives.push_back(entity::Effect::of(i).scaled(c.duration_scale));
        c.effects |= 1ull << i.effect;
    }
    const u32 colour = 0xFF000000u | static_cast<u32>(item::potion_facts(c.potion).colour);
    ents_.set_cloud_particle(ents_.by_slot(c.slot),
                             c.custom.none() ? particle_with(fx::kColouredParticle, colour, 1.0f).wire : c.custom.wire);
}

u32 Game::spawn_cloud(const CloudSpec& made) {
    if (UNLIKELY(ents_.full())) return kNone;
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_cloud(uuid, made.x, made.y, made.z, 0.0f, 0.0f);
    const u32 row = ents_.by_slot(slot);
    ents_.set_cloud_radius(row, held_radius(made.radius));
    Cloud& c = clouds_[cloud_of_slot_[slot]];
    c.duration = made.duration, c.wait = made.wait, c.reapplication = made.reapplication;
    c.duration_on_use = made.duration_on_use;
    c.radius_on_use = made.radius_on_use, c.radius_per_tick = made.radius_per_tick;
    c.duration_scale = made.duration_scale;
    if (const u32 owner = ents_.resolve(made.owner); owner != kNone)
        c.owner = refer_to(owner);
    else
        c.owner = made.away;
    if (!made.potion.empty()) c.potion = made.potion.with_count(1);
    // addEffect: "setPotionContents(potionContents.withEffectAdded(effect))".
    for (const entity::Effect& e : made.effects) {
        if (c.potion.empty()) c.potion = ItemStack(gen::item::kLingeringPotion, 1);
        c.potion = item::with_effect_added(c.potion, item::EffectInstance{e.effect, e.amplifier, e.flags, e.duration});
    }
    if (made.particle != kNone) c.custom = particle_with(made.particle, 0xFFFFFFFFu, made.particle_power);
    if (!c.potion.empty() || !c.custom.none()) cloud_contents(c);
    return row;
}

// ---------------------------------------------------------------------------- its tick

// "radius = radius + by; if (radius < 0.5f) { discard(); return; } setRadius(radius)": true, and it is gone. (`radius` is not
// held to what a cloud may be, as it is not in vanilla: how far it reaches in this tick.)
bool Game::cloud_shrinks(u32 slot, float by, float& radius) {
    radius = radius + by;
    if (!(radius >= kMinimalRadius)) {
        remove_cloud(slot);
        return true;
    }
    ents_.set_cloud_radius(ents_.by_slot(slot), held_radius(radius));
    return false;
}

// AreaEffectCloud.tick: Entity.baseTick - it is in no portal and in no block that asks, for it never moves -, then serverTick:
// over when its time is, which begins when its wait ends; it waits, and is shown to; it grows or shrinks; and with every fifth
// tick whoever lives in it, within its radius on the ground, has all that its potion gives - an instant effect by half - and is
// let be for its reapplication delay. It may be smaller by each, or shorter-lived, and gone with one.
void Game::tick_cloud(u32 slot, u32 row) {
    const i32 age = clouds_[cloud_of_slot_[slot]].age = java_add(clouds_[cloud_of_slot_[slot]].age, 1);  // Entity.commonTick
    phys::Motion m = motion_of(row);
    phys::World w = phys_world();
    phys::Kind kind = phys::kCloud;
    const PoseSize size = size_of(row);
    phys::resize(kind, size.width, size.height, size.eyes);
    phys::Body& body = movers_[slot].body;
    const double began[3] = {m.pos[0], m.pos[1], m.pos[2]};
    if (UNLIKELY(phys::still_tick(w, kind, m, body) == phys::Fate::kGone)) return remove_cloud(slot);  // under the world
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    took_fire(row, body, began, false);

    const Cloud& now = clouds_[cloud_of_slot_[slot]];
    if (now.duration != kInfinite && java_sub(age, now.wait) >= now.duration) return remove_cloud(slot);
    const bool waits = age < now.wait;
    ents_.set_cloud_waits(row, waits);
    if (waits) return;
    float radius = ents_.cloud_radius(row);
    if (now.radius_per_tick != 0.0f && cloud_shrinks(slot, now.radius_per_tick, radius)) return;
    if (LIKELY(age % kBetweenApplications != 0)) return;
    {
        Cloud& c = clouds_[cloud_of_slot_[slot]];
        // (...and who is gone for good: with a delay without an end, a cloud over a spawner would keep every one of them.)
        std::erase_if(c.victims, [&](const Cloud::Victim& v) { return age >= v.until || ents_.resolve(v.who) == kNone; });
        if (c.gives.empty()) {  // "if (!potionContents.hasEffects()) victims.clear()"
            c.victims.clear();
            return;
        }
    }
    // (box_of: as wide as it is by now.)
    living_in(box_of(ents_.by_slot(slot)), cloud_near_);
    for (usize i = 0; i < cloud_near_.size(); ++i) {
        const entity::Handle who = cloud_near_[i];
        u32 victim = ents_.resolve(who);
        row = ents_.by_slot(slot);
        if (victim == kNone) continue;
        {
            const Cloud& c = clouds_[cloud_of_slot_[slot]];
            if (std::any_of(c.victims.begin(), c.victims.end(), [&](const Cloud::Victim& v) { return v.who == who; })) continue;
            // isAffectedByPotions: "!isDeadOrDying()" - of an armor stand no; and one that can have none of it is let be.
            if (dead_or_dying(victim) || ents_.type[victim] == entity_type::kArmorStand) continue;
            if (!can_be_affected_by(ents_.type[victim], c.effects)) continue;
        }
        const double xd = ents_.x[victim] - ents_.x[row], zd = ents_.z[victim] - ents_.z[row];
        if (xd * xd + zd * zd > static_cast<double>(radius * radius)) continue;
        if (UNLIKELY(!may_give())) break;  // (he is no victim yet: with its next fifth tick)
        u32 gives;
        u32 owner_slot = kNone;
        {
            Cloud& c = clouds_[cloud_of_slot_[slot]];
            c.victims.push_back({who, java_add(age, c.reapplication)});
            gives = static_cast<u32>(c.gives.size());
            // getOwner: EntityReference.getLivingEntity - "level.getEntityInAnyDimension": here an owner who is in another
            // dimension is not found, and what the cloud does meanwhile is nobody's doing. It is theirs again when they are back.
            if (const u32 owner = referred(c.owner); owner != kNone && living(owner)) owner_slot = ents_.slot[owner];
        }
        for (u32 k = 0; k < gives; ++k) {
            // (What an effect does may be the end of somebody, and make entities - a cloud among them.)
            if ((victim = ents_.resolve(who)) == kNone || !is_cloud(slot)) break;
            const entity::Effect e = clouds_[cloud_of_slot_[slot]].gives[k];
            ++given_;
            if (fx::kInfo[e.effect].instantaneous)
                apply_instant_effect(victim, e.effect, e.amplifier, 0.5, slot, owner_slot);
            else
                add_effect(victim, e, slot);
        }
        if (!is_cloud(slot)) return;
        Cloud& c = clouds_[cloud_of_slot_[slot]];
        if (c.radius_on_use != 0.0f && cloud_shrinks(slot, c.radius_on_use, radius)) return;
        if (c.duration_on_use != 0 && c.duration != kInfinite && (c.duration = java_add(c.duration, c.duration_on_use)) <= 0)
            return remove_cloud(slot);
    }
}

// ---------------------------------------------------------------------------- as a tag

// readAdditionalSaveData. False, and `why`: it asks for what this server does not read.
bool Game::read_cloud_tag(nbt::Tag tag, CloudTag& out, std::string& why) {
    CloudState& s = out.state;
    s.age = int_or(tag, "Age", 0);
    s.duration = int_or(tag, "Duration", kInfinite);
    s.wait = int_or(tag, "WaitTime", 20);
    s.reapplication = int_or(tag, "ReapplicationDelay", 20);
    s.duration_on_use = int_or(tag, "DurationOnUse", 0);
    s.radius_on_use = float_or(tag, "RadiusOnUse", 0.0f);
    s.radius_per_tick = float_or(tag, "RadiusPerTick", 0.0f);
    out.radius = held_radius(float_or(tag, "Radius", 3.0f));
    s.owner.some = uuid_of(tag.get("Owner"), s.owner.id);
    if (!read_particle(tag.get("custom_particle"), s.custom)) {
        why = "Particles with options this server does not read";
        return false;
    }
    if (const nbt::Tag contents = tag.get("potion_contents")) {  // PotionContents.CODEC: as the component of a stack
        base::ByteBuf value;
        const item::Verdict v = item::value_from_nbt(item::component::kPotionContents, contents, value);
        if (v == item::Verdict::kUnsupported) {
            why = "Potions with contents this server does not read";
            return false;
        }
        if (v == item::Verdict::kOk) {
            item::PatchBuilder patch;
            patch.set(item::component::kPotionContents, {value.data, value.len});
            item::PatchId id = 0;
            if (patch.build(id) == item::Verdict::kOk)
                s.potion = ItemStack(gen::item::kLingeringPotion, 1, item::sanitized(gen::item::kLingeringPotion, id));
        }
    }
    s.duration_scale = float_or(tag, "potion_duration_scale", 1.0f);
    return true;
}

// ...onto the cloud that was made for it, or onto one that is in the world: whom that has reached, and when it may again, no tag
// says, and it goes on.
void Game::load_cloud(u32 slot, CloudTag&& tag) {
    Cloud& c = clouds_[cloud_of_slot_[slot]];
    static_cast<CloudState&>(c) = std::move(tag.state);
    ents_.set_cloud_radius(ents_.by_slot(slot), tag.radius);
    cloud_contents(c);
}

// addAdditionalSaveData.
void Game::write_cloud_tag(u32 slot, nbt::Writer& w) const {
    const Cloud& c = clouds_[cloud_of_slot_[slot]];
    w.put_int("Age", c.age);
    w.put_int("Duration", c.duration);
    w.put_int("WaitTime", c.wait);
    w.put_int("ReapplicationDelay", c.reapplication);
    w.put_int("DurationOnUse", c.duration_on_use);
    w.put_float("RadiusOnUse", c.radius_on_use);
    w.put_float("RadiusPerTick", c.radius_per_tick);
    w.put_float("Radius", ents_.cloud_radius(ents_.by_slot(slot)));
    if (!c.custom.none()) w.put_raw("custom_particle", nbt::kCompound, {c.custom.tag.data() + 1, c.custom.tag.size() - 1});
    if (c.owner.some) put_uuid(w, "Owner", c.owner.id);
    // "if (!potionContents.equals(PotionContents.EMPTY))"
    if (const item::Patches::Found f = item::effective(c.potion, item::component::kPotionContents);
        f.state == item::Patches::State::kSet && !item::potion_facts(c.potion).empty)
        item::value_to_nbt(item::component::kPotionContents, f.value, w, "potion_contents");
    if (c.duration_scale != 1.0f) w.put_float("potion_duration_scale", c.duration_scale);
}

// ---------------------------------------------------------------------------- a creeper's

// Creeper.spawnLingeringCloud: what effects a creeper has as it goes off are left where it stood, each for a quarter of its time.
void Game::creeper_cloud(u32 row) {
    const std::span<const entity::Active> effects = ents_.effects.list(ents_.slot[row]);
    if (LIKELY(effects.empty())) return;
    CloudSpec cloud;
    cloud.x = ents_.x[row], cloud.y = ents_.y[row], cloud.z = ents_.z[row];
    cloud.radius = 2.5f;
    cloud.radius_on_use = -0.5f;
    cloud.wait = 10;
    cloud.duration = 300;
    cloud.duration_scale = 0.25f;
    cloud.radius_per_tick = -cloud.radius / static_cast<float>(cloud.duration);
    for (const entity::Active& a : effects) cloud.effects.push_back(a.now);
    spawn_cloud(cloud);
}

// ---------------------------------------------------------------------------- what the dragon spits

// "new DragonFireball(level, dragon, direction)", then "snapTo(x, y, z, 0.0f, 0.0f)" (DragonStrafePlayerPhase): the dragon's, off
// at a tenth of a block a tick (assignDirectionalMovement: "direction.normalize().scale(accelerationPower)").
u32 Game::shoot_dragon_fireball(u32 dragon, const double from[3], const double direction[3]) {
    if (UNLIKELY(ents_.full())) return kNone;
    double v[3] = {0, 0, 0};
    const double length = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
    if (!(length < 9.999999747378752E-6))
        for (u32 a = 0; a < 3; ++a) v[a] = direction[a] / length * 0.1;
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 slot = add_shot(entity_type::kDragonFireball, uuid, from[0], from[1], from[2], v, 0.0f, 0.0f, {}, dragon);
    const u32 row = ents_.by_slot(slot);
    ents_.flags[row] |= entity::flag::kNeedsSync;
    return row;
}

// DragonFireball.onHit, behind Projectile's (which tells the block): through whoever shot it, and on - or a cloud of breath,
// about the first within four blocks of it (else where it is), that grows from three blocks to seven in half a minute. `victim`:
// whom it hit, 0 for a block.
void Game::dragon_fireball_hit(u32 slot, entity::Handle victim) {
    const Shot& s = shots_[slot];
    // ownedBy: "owner.matches(entity)", by its UUID - which a part of the dragon is not known by (EnderDragonPart has its own).
    if (const u32 hit = ents_.resolve(victim);
        hit != kNone && s.met_part == kNone && s.has_owner && ents_.uuid[hit] == s.owner_uuid)
        return;
    const u32 row = ents_.by_slot(slot);
    CloudSpec cloud;
    cloud.x = ents_.x[row], cloud.y = ents_.y[row], cloud.z = ents_.z[row];
    if (const u32 owner = shot_owner(slot); owner == kNone)
        cloud.away = owner_away(slot);
    else if (living(owner))
        cloud.owner = ents_.handle(owner);
    cloud.particle = gen::particle::kDragonBreath;
    cloud.radius = 3.0f;
    cloud.duration = 600;
    cloud.radius_per_tick = (7.0f - cloud.radius) / static_cast<float>(cloud.duration);
    cloud.duration_scale = 0.25f;
    cloud.effects.push_back({1, static_cast<u8>(fx::kInstantDamage), 1});
    std::vector<entity::Handle> near;
    living_in(world::inflated(box_of(row), 4.0, 2.0, 4.0), near);
    for (const entity::Handle h : near) {
        const u32 who = ents_.resolve(h);
        const double dx = ents_.x[row] - ents_.x[who], dy = ents_.y[row] - ents_.y[who], dz = ents_.z[row] - ents_.z[who];
        if (dx * dx + dy * dy + dz * dz < kFireballRange * kFireballRange) {
            cloud.x = ents_.x[who], cloud.y = ents_.y[who], cloud.z = ents_.z[who];
            break;
        }
    }
    const entity::Cold* cold = ents_.cold(row);
    const bool silent = cold && (cold->bits & entity::cold::kSilent);
    level_event(kEventFireballSplash, {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])},
                silent ? -1 : 1);
    spawn_cloud(cloud);
    remove_shot(slot);
}

}  // namespace server
