// SPDX-License-Identifier: GPL-3.0-or-later
// The wither (net.minecraft.world.entity.boss.wither.WitherBoss, 26.3): what is its class's own beside its goals
// (tools/mcgen/mobs/wither.py) and how its body flies (gen_physics.FLIES), each function named for the method it follows:
//   WitherBoss.aiStep                 it comes up over whom its middle head is after, and goes for that one (phys::wither_heads)
//   WitherBoss.customServerAiStep     it gathers its strength for eleven seconds and blows up; then its two other heads look for
//                                     somebody each and shoot, it breaks what is about it a second after it was hit, and it mends
//   WitherBoss.performRangedAttack    out of which head, and by one in a thousand a blue skull (the skull: wither_skulls.cpp)
//   WitherBoss.hurtServer             whom it lets hurt it; below half its health no arrow does
//   WitherBoss.bossEvent, startSeenByPlayer, stopSeenByPlayer    its bar, which whoever sees it is shown
//   WitherBoss.checkDespawn           it goes in a peaceful game, and is not gone for being far away
//   LivingEntity.createWitherRose     what it killed leaves a rose
// It is built in server/blocks/golems.cpp (WitherSkullBlock.checkSpawn).
//
// What is NOT here: its scale (getScale: where its heads are, how wide it breaks), which nothing here has; what its client draws
// of it (which way its two heads look, its smoke).
#include <cmath>
#include <memory>
#include <vector>

#include "phys/flight.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/save/tag_values.hpp"
#include "text/component.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
using entity::DamageSource;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace of_wither = proto::gen::mobs::wither;

namespace {

constexpr u32 kNone = entity::kNone;

constexpr i32 kGathersFor = 220;                    // WitherBoss.INVULNERABLE_TICKS
constexpr u32 kLevelEventWitherBreaksBlock = 1022;  // LevelEvent.SOUND_WITHER_BLOCK_BREAK
constexpr u32 kLevelEventWitherSpawns = 1023;       // LevelEvent.SOUND_WITHER_BOSS_SPAWN
constexpr u32 kLevelEventWitherShoots = 1024;       // LevelEvent.SOUND_WITHER_BOSS_SHOOT
constexpr i32 kStarAge = -6000;  // ItemEntity.setExtendedLifetime: "this.age = -6000", twice as long as any other

// "is(EntityTypeTags.WITHER_FRIENDS)"
bool is_friend(u32 type) { return base::among(of_wither::kFriends, type); }

}  // namespace

struct Wither;
template <>
struct ClassCode<Wither> {
    using T = Game::MobTick;

    static WitherOwn& own_of(ai::Mind& m) { return own<WitherOwn>(m, mobs::kClassWitherBoss); }

    // getInvulnerableTicks: what `Invul` says, and so any int.
    static i32 gathers(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, ed::wither_boss::kIdInv)); }
    static void set_gathers(Game& g, u32 row, i32 ticks) { g.ents_.set_shown(row, ed::wither_boss::kIdInv, ticks); }

    // getAlternativeTarget(headIndex): the id of an entity, nought for none.
    static i32 head_target(const Game& g, u32 row, u32 head) {
        static_assert(ed::wither_boss::kTargetB == ed::wither_boss::kTargetA + 1 &&
                      ed::wither_boss::kTargetC == ed::wither_boss::kTargetA + 2);
        return static_cast<i32>(g.ents_.shown(row, ed::wither_boss::kTargetA + head));
    }
    static void set_head_target(Game& g, u32 row, u32 head, i32 id) {
        g.ents_.set_shown(row, ed::wither_boss::kTargetA + head, id);
    }

    static bool powered(const Game& g, u32 row) { return g.health(row) <= g.max_health(row) / 2.0f; }  // isPowered

    // "bossEvent.setName(getDisplayName())"
    static void name_bar(Game& g, u32 row, BossBar& bar) {
        base::ByteBuf name;
        g.display_name(row).encode(name);
        g.bar_name(bar, {name.data, name.len});
    }

    // "new ServerBossEvent(Mth.createInsecureUUID(random), getDisplayName(), PURPLE, PROGRESS)", "e.setDarkenScreen(true)". (Its
    // name says whose it is by the UUID it has: vanilla's is of the one its constructor drew, which one that was loaded has no
    // more.)
    static void made(Game& g, ai::Mind& m) {
        std::unique_ptr<BossBar>& bar = g.mob_bars_[m.slot];
        if (!bar) bar = std::make_unique<BossBar>();
        own_of(m).bar = bar.get();
        bar->id = {(g.random() & ~0xF000ull) | 0x4000ull, (g.random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
        bar->color = bar_color::kPurple, bar->overlay = bar_overlay::kProgress;
        bar->darkens_screen = true;
        name_bar(g, g.ents_.by_slot(m.slot), *bar);
    }

    static void seen(Game& g, u32 row, u32 pi, bool sees) {
        const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        if (!m) return;
        BossBar& bar = *own<WitherOwn>(*m, mobs::kClassWitherBoss).bar;
        if (sees)
            g.bar_add(bar, pi);
        else
            g.bar_remove(bar, pi);
    }

    // (ChunkMap.removeEntity: "for (ServerPlayerConnection c : seenBy) serverEntity.removePairing(c.getPlayer())")
    static void removed(Game& g, u32 slot, bool) {
        const auto at = g.mob_bars_.find(slot);
        if (at == g.mob_bars_.end()) return;
        g.bar_remove_all(*at->second);
        g.mob_bars_.erase(at);
    }

    static void named(Game& g, u32 row) {
        if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) name_bar(g, row, *own_of(*m).bar);
    }

    // "setInvulnerableTicks(input.getIntOr("Invul", 0)); if (hasCustomName()) bossEvent.setName(getDisplayName())"
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        set_gathers(g, row, int_or(tag, "Invul", 0));
        if (const entity::Cold* c = g.ents_.cold(row); c && !c->name.empty()) name_bar(g, row, *own_of(m).bar);
    }

    static void write(const Game& g, u32 row, const ai::Mind&, nbt::Writer& w, bool all) {
        if (const i32 ticks = gathers(g, row); all || ticks != 0) w.put_int("Invul", ticks);
    }

    // ---------------------------------------------------------------------------- its tick

    // getHeadX, getHeadY, getHeadZ: the middle one is over it, the others 1.3 blocks to its sides. (The third of three is as the
    // first is: what its heads shoot is told apart by "i + 1", which comes to 2 and 3, and a turn is a half for each.)
    static void head_at(const T& t, i32 head, double out[3]) {
        out[0] = t.self.x, out[2] = t.self.z;
        out[1] = t.self.y + static_cast<double>(head <= 0 ? 3.0f : 2.2f);
        if (head <= 0) return;
        const float angle = (t.mind.body_yaw + static_cast<float>(180 * (head - 1))) * 0.017453292f;
        out[0] = t.self.x + static_cast<double>(phys::mth_cos(static_cast<double>(angle))) * 1.3;
        out[2] = t.self.z + static_cast<double>(phys::mth_sin(static_cast<double>(angle))) * 1.3;
    }
    static BlockPos block_of_it(const T& t) { return {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}; }

    // performRangedAttack(head, tx, ty, tz, dangerous). False: the wither is gone.
    static bool shoot(T& t, i32 head, double tx, double ty, double tz, bool dangerous) {
        Game& g = t.g;
        if (!g.silent(t.row)) g.level_event(kLevelEventWitherShoots, block_of_it(t), 0);
        double from[3];
        head_at(t, head, from);
        const double direction[3] = {tx - from[0], ty - from[1], tz - from[2]};
        g.shoot_wither_skull(t, from, direction, dangerous);
        return t.row != kNone;
    }
    // performRangedAttack(head, target): at the middle of whom it looks at; the middle head's is blue one time in a thousand.
    static bool shoot_at(T& t, i32 head, u32 target) {
        Game& g = t.g;
        const bool dangerous = head == 0 && t.next_float() < 0.001f;
        return shoot(t, head, g.ents_.x[target], g.ents_.y[target] + static_cast<double>(g.size_of(target).eyes) * 0.5,
                     g.ents_.z[target], dangerous);
    }
    static void ranged(T& t, u32 target, float) { shoot_at(t, 0, target); }

    // ServerLevel.getNearbyEntities(LivingEntity.class, TARGETING_CONDITIONS, this, getBoundingBox().inflate(20.0, 8.0, 20.0)),
    // and one of them, drawn: "TargetingConditions.forCombat().range(20.0).selector(LIVING_ENTITY_SELECTOR)".
    static u32 somebody_near(T& t) {
        Game& g = t.g;
        const world::Aabb area =
            world::inflated(world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height), 20.0, 8.0, 20.0);
        Game::Targeting how;
        how.combat = true;
        how.range = 20.0;
        std::vector<u32> near;  // (nothing is allocated where nobody is, which is what it finds again and again)
        g.nearest_where(
            t, [](u32 type) { return entity_type::kInfo[type].living && type != entity_type::kArmorStand && !is_friend(type); },
            area, how, t.self.x, t.self.y, t.self.z,
            [&](u32 who) {
                if (g.can_target(t, who, how)) near.push_back(who);
                return false;
            });
        return near.empty() ? kNone : near[t.next_int(static_cast<u32>(near.size()))];
    }

    // "for (BlockPos pos : BlockPos.betweenClosed(...)) if (canDestroy(level.getBlockState(pos))) destroyed =
    // level.destroyBlock(pos, true, this) || destroyed": a block about it to each side, from its feet to over its heads.
    static void break_about(T& t) {
        Game& g = t.g;
        const BlockPos at = block_of_it(t);
        const i32 width = floor_int(static_cast<double>(t.self.width / 2.0f + 1.0f));
        const i32 height = floor_int(static_cast<double>(t.self.height));
        bool destroyed = false;
        for (i32 z = at.z - width; z <= at.z + width; ++z)
            for (i32 y = at.y; y <= at.y + height; ++y)
                for (i32 x = at.x - width; x <= at.x + width; ++x) {
                    if (!world::wither_breaks(g.world_.block(x, y, z))) continue;
                    destroyed |= g.break_block({x, y, z}, true, Game::kUpdateLimit, g.ents_.by_slot(t.slot));
                    if (UNLIKELY(g.ents_.by_slot(t.slot) == kNone)) return void(t.row = kNone);
                }
        t.row = g.ents_.by_slot(t.slot);
        if (destroyed && !g.silent(t.row)) g.level_event(kLevelEventWitherBreaksBlock, at, 0);
    }

    // The end of its gathering: "level.explode(this, getX(), getEyeY(), getZ(), 7.0f, false, ExplosionInteraction.MOB); if
    // (!isSilent()) level.globalLevelEvent(1023, blockPosition(), 0)".
    static void burst(T& t) {
        Game& g = t.g;
        Game::Blast blast = Game::tnt_blast();
        blast.by_source = true;
        blast.interaction = Game::Blast::kMob;
        g.explode(t.self.x, t.self.eye_y(), t.self.z, 7.0f, t.slot, &blast);
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        if (!g.silent(t.row)) g.global_level_event(kLevelEventWitherSpawns, block_of_it(t), 0);
    }

    // While getInvulnerableTicks is over nought its customServerAiStep is this and no more.
    static bool under_way(const Game& g, u32 row, const ai::Mind&) { return gathers(g, row) > 0; }
    static void gather(T& t) {
        Game& g = t.g;
        const i32 left = gathers(g, t.row) - 1;
        g.bar_progress(*own_of(t.mind).bar, 1.0f - static_cast<float>(left) / static_cast<float>(kGathersFor));
        if (left <= 0) {
            burst(t);
            if (t.row == kNone) return;
        }
        set_gathers(g, t.row, left);
        if (static_cast<i32>(g.tick_count_in_turn(t.slot)) % 10 == 0) g.heal(t.row, 10.0f);
    }

    static void step(T& t) {
        Game& g = t.g;
        if (under_way(g, t.row, t.mind)) return gather(t);
        WitherOwn& o = own_of(t.mind);
        const i32 ticks = static_cast<i32>(g.tick_count_in_turn(t.slot));
        for (u32 head = 1; head < 3; ++head) {
            if (ticks < o.next_head_update[head - 1]) continue;
            o.next_head_update[head - 1] = java_add(ticks, 10 + static_cast<i32>(t.next_int(10)));
            // "if ((NORMAL || HARD) && idleHeadUpdates[i - 1]++ > 15)": somewhere about it, a blue one.
            if ((g.difficulty_ == Difficulty::kNormal || g.difficulty_ == Difficulty::kHard) &&
                o.idle_head_updates[head - 1]++ > 15) {
                // Mth.nextDouble(random, min, max): "min >= max ? min : random.nextDouble() * (max - min) + min"
                const auto about = [&](double v, double range) {
                    const double min = v - range, max = v + range;
                    return min >= max ? min : t.next_double() * (max - min) + min;
                };
                const double x = about(t.self.x, 10.0), y = about(t.self.y, 5.0), z = about(t.self.z, 10.0);
                if (!shoot(t, static_cast<i32>(head) + 1, x, y, z, true)) return;
                o.idle_head_updates[head - 1] = 0;
            }
            if (const i32 id = head_target(g, t.row, head); id > 0) {
                const u32 current = g.in_level(g.ents_.by_net_id(id));
                const auto far = [&] {
                    const double dx = t.self.x - g.ents_.x[current], dy = t.self.y - g.ents_.y[current],
                                 dz = t.self.z - g.ents_.z[current];
                    return dx * dx + dy * dy + dz * dz > 900.0;
                };
                if (current == kNone || !g.living(current) || !g.can_attack(t.row, current) || far() ||
                    !g.has_line_of_sight(t, current)) {
                    set_head_target(g, t.row, head, 0);
                } else {
                    if (!shoot_at(t, static_cast<i32>(head) + 1, current)) return;
                    o.next_head_update[head - 1] = java_add(ticks, 40 + static_cast<i32>(t.next_int(20)));
                    o.idle_head_updates[head - 1] = 0;
                }
            } else if (const u32 who = somebody_near(t); who != kNone) {
                set_head_target(g, t.row, head, g.ents_.net_id(who));
            }
        }
        const u32 target = g.target_of(t.row, t.mind);
        set_head_target(g, t.row, 0, target != kNone ? g.ents_.net_id(target) : 0);
        // "if (this.destroyBlocksTick == 0 && level.getGameRules().get(GameRules.MOB_GRIEFING))"
        if (o.destroy_blocks_tick > 0 && --o.destroy_blocks_tick == 0 && g.mob_griefing_) {
            break_about(t);
            if (t.row == kNone) return;
        }
        if (ticks % 20 == 0) g.heal(t.row, 1.0f);
        g.bar_progress(*o.bar, g.health(t.row) / g.max_health(t.row));
    }

    // (What it goes for as its next tick begins: one that is after nobody and stands is at rest.)
    static bool after(Game& g, u32, u32 row, ai::Mind& m) {
        WitherOwn& o = own_of(m);
        o.goes_for = head_target(g, row, 0);
        return o.goes_for > 0;
    }

    // ---------------------------------------------------------------------------- a fight

    // WitherBoss.LIVING_ENTITY_SELECTOR: "!target.is(EntityTypeTags.WITHER_FRIENDS) && target.attackable()". (An armor stand,
    // which alone is not attackable, is not looked at: Goals::nearest_target_can_use.)
    static bool is_prey(const T& t, u32 who) { return !is_friend(t.g.ents_.type[who]); }

    static bool hurt(Game& g, u32 row, const DamageSource& source, float damage) {
        if (g.invulnerable_to_base(row, source) || g.immune_to(row, source)) return false;  // isInvulnerableTo
        const u32 cause = source.cause == entity::kNoEntity ? kNone : g.ents_.by_slot(source.cause);
        const u32 by = cause == kNone ? entity_type::kCount : g.ents_.type[cause];
        // "source.is(DamageTypeTags.WITHER_IMMUNE_TO) || source.getEntity() instanceof WitherBoss"
        if (source.is(dmg::kTagWitherImmuneTo) || by == entity_type::kWither) return false;
        if (gathers(g, row) > 0 && !source.is(dmg::kTagBypassesInvulnerability)) return false;
        // "if (isPowered()) if (source.getDirectEntity() instanceof AbstractArrow || .. instanceof WindCharge || .. instanceof
        // IceBall) return false": a player's charge, or a dispenser's - a breeze's is a BreezeWindCharge.
        if (powered(g, row) && source.direct != entity::kNoEntity && g.is_shot(source.direct)) {
            const u8 kind = g.shots_[source.direct].kind;
            if (Game::arrow_kind(kind) || kind == Game::kShotWindCharge || kind == Game::kShotIceBall) return false;
        }
        if (cause != kNone && is_friend(by)) return false;
        if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) {
            WitherOwn& o = own_of(*m);
            if (o.destroy_blocks_tick <= 0) o.destroy_blocks_tick = 20;
            for (i32& idle : o.idle_head_updates) idle = java_add(idle, 3);
        }
        return g.hurt_living(row, source, damage);
    }

    // dropCustomDeathLoot, behind Mob's: "spawnAtLocation(level, Items.NETHER_STAR)", and "setExtendedLifetime()".
    static void drops(Game& g, u32 row, const DamageSource&) {
        if (!g.mob_drops_) return;  // shouldDropLoot
        g.spawn_item(ItemStack(gen::item::kNetherStar, 1), g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], 10,
                     static_cast<u64>(i64{kStarAge}));
    }

    // checkDespawn: "if (PEACEFUL && !getType().isAllowedInPeaceful()) discard(); else noActionTime = 0".
    static bool despawn(Game& g, u32 slot, u32, ai::Mind& m) {
        if (UNLIKELY(g.difficulty_ == Difficulty::kPeaceful)) {
            g.remove_entity(slot);
            return false;
        }
        m.no_action_time = 0;
        return true;
    }
};

constinit const ClassHooks kHooksWitherBoss = {
    .step = ClassCode<Wither>::step,
    .after = ClassCode<Wither>::after,
    .under_way = ClassCode<Wither>::under_way,
    .goes_on = ClassCode<Wither>::gather,
    .ranged = ClassCode<Wither>::ranged,
    .hurt = ClassCode<Wither>::hurt,
    .drops = ClassCode<Wither>::drops,
    .seen = ClassCode<Wither>::seen,
    .removed = ClassCode<Wither>::removed,
    .despawn = ClassCode<Wither>::despawn,
    .made = ClassCode<Wither>::made,
    .loaded = ClassCode<Wither>::loaded,
    .write = ClassCode<Wither>::write,
    .named = ClassCode<Wither>::named,
};

bool kSelectFnWitherPrey(const Game::MobTick& t, u32 who) { return ClassCode<Wither>::is_prey(t, who); }

// WitherBoss$WitherDoNothingGoal: "return getInvulnerableTicks() > 0".
constinit const GoalOps kGoalOpsWitherDoNothing = {
    .can_use = [](Game::MobTick& t, const GoalOps::Row&, void*) { return ClassCode<Wither>::gathers(t.g, t.row) > 0; }};

// What a class's aiStep does to its body before it calls super's - a wither's alone (gen_physics.FLIES: acts_first): behind the
// base tick, and before what is left of a velocity under 0.003 is dropped. "level().getEntity(getAlternativeTarget(0))", which
// may lie dying.
void Game::acts_first(u32 row, phys::Motion& m) {
    double at[3];
    const double* target = nullptr;
    if (const ai::Mind* mind = mind_of(ents_.slot[row])) {
        const i32 id = own<WitherOwn>(*mind, mobs::kClassWitherBoss).goes_for;
        if (const u32 who = id > 0 ? in_level(ents_.by_net_id(id)) : kNone; who != kNone) {
            at[0] = ents_.x[who], at[1] = ents_.y[who], at[2] = ents_.z[who];
            target = at;
        }
    }
    phys::wither_heads(m, ents_.yaw[row], target, health(row) <= max_health(row) / 2.0f);  // isPowered
}

// WitherBoss.makeInvulnerable, of one that was built: "setInvulnerableTicks(220); bossEvent.setProgress(0.0f);
// setHealth(getMaxHealth() / 3.0f)".
void Game::make_invulnerable(u32 row) {
    ClassCode<Wither>::set_gathers(*this, row, kGathersFor);
    if (const auto bar = mob_bars_.find(ents_.slot[row]); bar != mob_bars_.end()) bar_progress(*bar->second, 0.0f);
    set_health(row, max_health(row) / 3.0f);
}

// LivingEntity.createWitherRose(killer), of whoever has just left what it leaves - a player too (ServerPlayer.die): who died by a
// wither leaves a rose where its feet were, where one can stand in air, and else one to pick up. The killer is getKillCredit()
// (Tracks::kill_credit). Without the rule mob_griefing none is planted.
void Game::create_wither_rose(u32 row, u32 killer) {
    if (LIKELY(killer == kNone || ents_.type[killer] != entity_type::kWither)) return;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const BlockPos pos{floor_int(x), floor_int(y), floor_int(z)};
    const auto rose = static_cast<world::BlockState>(gen::block::kWitherRose);
    if (mob_griefing_ && world::is_air(world_.block(pos.x, pos.y, pos.z)) && can_survive(rose, pos)) {
        set_block(pos, rose);
        return;
    }
    spawn_item(ItemStack(gen::item::kWitherRose, 1), x, y, z, 0);
}

}  // namespace server
