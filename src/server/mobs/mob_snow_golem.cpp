// SPDX-License-Identifier: GPL-3.0-or-later
// The snow golem (net.minecraft.world.entity.animal.golem.SnowGolem, 26.3): what is its class's own beside the goals
// (gen_mobs.PORTED_MOBS has those; its RangedAttackGoal is goals_attack.cpp's), each function named for the method
// it follows:
//   SnowGolem.performRangedAttack       a snowball at whom it is after, thrown a little high
//   SnowGolem.aiStep                    where it is too warm it burns; where it stands it leaves snow
//   SnowGolem.shear                     shears take its pumpkin off, and it drops one carved
//   SnowGolem.add/readAdditionalSaveData its "Pumpkin"
// Water and rain hurt it as they hurt an enderman (Game::water_hurts, behind Game::mob_after).
// What is NOT here: the game rule mob_griefing, which aiStep asks before it leaves snow - as it is made, on; a
// dispenser's shears (ShearsDispenseItemBehavior: for no mob here yet).
#include <cmath>

#include "server/mobs/goals.hpp"

#include "server/items/loot.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace cold = entity::cold;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;

namespace {

constexpr u32 kNone = entity::kNone;

}  // namespace

// SnowGolem.performRangedAttack(target, power): a snowball made where its eyes are, a tenth lower ("owner.getEyeY() -
// 0.10000000149011612"), shot "xd, yd + yo - projectile.getY(), zd, 1.6f, rangedAttackUncertainty" - at the target's
// eyes less 1.1, a fifth of the distance higher, off by twelve (SnowGolem.rangedAttackUncertainty, whatever the
// difficulty) - and then it is heard. (Its power is not asked: Game::perform_ranged_attack does not hand it on.)
void Game::snow_golem_throw(MobTick& t, u32 target) {
    if (UNLIKELY(ents_.full())) return;
    const u32 slot = t.slot;
    const double xd = ents_.x[target] - t.self.x;
    const double yd = ents_.y[target] + static_cast<double>(size_of(target).eyes) - 1.100000023841858;
    const double zd = ents_.z[target] - t.self.z;
    const double yo = std::sqrt(xd * xd + zd * zd) * 0.20000000298023224;
    const double at[3] = {t.self.x, t.self.eye_y() - 0.10000000149011612, t.self.z};
    phys::Motion m{{at[0], at[1], at[2]}, {0, 0, 0}};
    float rot[2] = {0, 0};
    double drawn[6];
    for (double& d : drawn) d = random_double();
    phys::shoot(m, rot, xd, yd + yo - at[1], zd, 1.6f, 12.0f, drawn);
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    const u32 shot = add_shot(entity_type::kSnowball, uuid, m.pos[0], m.pos[1], m.pos[2], m.vel, rot[0], rot[1],
                              ItemStack(gen::item::kSnowball, 1), t.row);
    ents_.flags[ents_.by_slot(shot)] |= entity::flag::kNeedsSync;
    if ((t.row = ents_.by_slot(slot)) == kNone) return;
    // "playSound(SoundEvents.SNOW_GOLEM_SHOOT, 1.0f, 0.4f / (getRandom().nextFloat() * 0.4f + 0.8f))"
    const float pitch = 0.4f / (random_float() * 0.4f + 0.8f);
    const entity::Cold* c = ents_.cold(t.row);
    if (!(c && (c->bits & cold::kSilent)))
        play_sound(gen::sound::kEntitySnowGolemShoot, gp::kEntity[entity_type::kSnowGolem].sound_source, t.self.x, t.self.y,
                   t.self.z, 1.0f, pitch);
}

// EnvironmentAttributes.SNOW_GOLEM_MELTS at its position: its dimension's, unless the biome of the cell of four it is
// in says otherwise (EnvironmentAttributeReader.getValue: BiomeManager.getNoiseBiomeAtPosition, by Mth.floor of each).
// Every biome that says it says yes (gen_mobs checks), so either is enough.
bool Game::snow_golem_melts(u32 row) const {
    if (type_of(kDimensions[dimension_]).snow_golem_melts) return true;
    const u16 biome = noise_biome_at(floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row]));
    bool melts = false;
    for (const u16 b : gen::mobs::kSnowGolemMeltsBiomes) melts |= b == biome;
    return melts;
}

// SnowGolem.aiStep, behind Mob's: where it melts, "hurtServer(level, damageSources().onFire(), 1.0f)"; then, with
// mob_griefing (here: always), snow in each of the four cells a quarter of a block off its middle at its feet that
// are air and where a layer of snow would stay ("setBlockAndUpdate": all of a change's updates).
void Game::snow_golem_step(u32 slot, u32 row) {
    if (snow_golem_melts(row)) {
        hurt(row, entity::damage_of(dmg::kOnFire), 1.0f);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    const BlockState snow = static_cast<BlockState>(gen::block::kSnow);
    for (i32 i = 0; i < 4; ++i) {
        // "Mth.floor(getX() + (double)((float)((i % 2) * 2 - 1) * 0.25f))"
        const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
        const BlockPos at{floor_int(x + static_cast<double>(static_cast<float>((i % 2) * 2 - 1) * 0.25f)), floor_int(y),
                          floor_int(z + static_cast<double>(static_cast<float>((i / 2 % 2) * 2 - 1) * 0.25f))};
        if (!world::is_air(world_.block(at.x, at.y, at.z)) || !can_survive(snow, at)) continue;
        set_block(at, snow, kUpdateAll);
        if ((row = ents_.by_slot(slot)) != kNone) game_event(events::kBlockPlace, at, row, snow);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
}

// SnowGolem.shear: "level.playSound(null, this, SoundEvents.SNOW_GOLEM_SHEAR, soundSource, 1.0f, 1.0f)", its pumpkin
// off - shown -, and what the table of a shorn snow golem gives - a carved pumpkin - where its eyes are
// ("spawnAtLocation(level, drop, getEyeHeight())": a stack as it comes, a tick's hop, ten ticks before it may be
// picked up).
void Game::shear_snow_golem(u32 row, const ItemStack& tool) {
    const u32 slot = ents_.slot[row];
    entity_sound(slot, gen::sound::kEntitySnowGolemShear, cb::Sound::kSourcePlayers, 1.0f, 1.0f);
    ents_.set_monster(row, cold::kSheared, true, ed::snow_golem::kPumpkin);  // setPumpkin(false)
    loot::Drop drops[loot::kMaxDrops];
    const u32 n = mob_loot(row, gen::loot::kShearSnowGolem, &tool, drops);
    if ((row = ents_.by_slot(slot)) == kNone) return;
    const double x = ents_.x[row], y = ents_.y[row] + static_cast<double>(size_of(row).eyes), z = ents_.z[row];
    for (u32 i = 0; i < n; ++i) spawn_item(loot::stack_of(drops[i]).with_count(drops[i].count), x, y, z, 10);
}

// SnowGolem.addAdditionalSaveData: "putBoolean("Pumpkin", hasPumpkin())" - in a chunk only when it has none (read
// back without it, it has one: getBooleanOr("Pumpkin", true)).
void Game::write_snow_golem_tag(u32 row, nbt::Writer& w, bool all) const {
    if (ents_.type[row] != entity_type::kSnowGolem) return;
    const bool pumpkin = !ents_.monster(row, cold::kSheared);
    if (all || !pumpkin) w.put_byte("Pumpkin", pumpkin ? 1 : 0);
}

}  // namespace server
