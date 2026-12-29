// SPDX-License-Identifier: GPL-3.0-or-later
// A rabbit (docs/conventions/mob-ai.md, "A class's hooks"): it goes nowhere but in hops, and stands still between two; it runs
// from players, wolves and monsters; it eats what is ripe of a garden of carrots. The one of its coats that none is born with is
// the killer rabbit's, who runs from nobody and goes for players and wolves.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   Rabbit (the constructor, setSpeedModifier, setJumping, startJumping, customServerAiStep, facePoint, setLandingDelay, aiStep,
//     getJumpPower and jumpFromGround - with phys::Steer -, setVariant, getSoundSource, playAttackSound, getBreedOffspring,
//     finalizeSpawn, getRandomRabbitVariant, applyImplicitComponent, add / readAdditionalSaveData),
//   Rabbit.RabbitJumpControl, Rabbit.RabbitMoveControl, Rabbit.RabbitPanicGoal, Rabbit.RabbitAvoidEntityGoal,
//   Rabbit.RaidGardenGoal, Rabbit.Variant, Rabbit.RabbitGroupData
//
// How a hop is made: its navigation goes on at the speed nought - every node of its way is told to the move control all the same
// (setWantedPosition) -, customServerAiStep sees that it wants to go somewhere and has stood long enough, turns it there and says
// that it jumps; and only one that jumps is given its speed back (nextJumpSpeed). It comes down, stands for ten ticks - three, of
// one that runs for its life - and goes on.
//
// Two things vanilla has that look like slips, and are kept:
//   * RabbitJumpControl.canJump is written and never decides anything (customServerAiStep sets it where a jump is asked for),
//     so it is not here;
//   * RaidGardenGoal.isValidTarget says no of the block it said yes of (canRaid is set by then), and canContinueToUse stops
//     the goal in the selector's next look: its way goes on without it, and it eats only what it stands at as the goal begins.
//
// What is NOT here:
//   * what only a client does: its hop and the tilt of its head (setupAnimationStates; setLeashData stops the one), its dust.
#include "server/mobs/class_hooks.hpp"

#include "ai/control.hpp"
#include "nbt/nbt.hpp"
#include "server/save/tag_values.hpp"
#include "text/text.hpp"
#include "world/block.hpp"

#include PROTO_GEN_GAME_EVENTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace ed = proto::gen::entity_data;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr u32 kNone = entity::kNone;

// Rabbit.Variant.id
enum Variant : i32 { kBrown = 0, kWhite = 1, kBlack = 2, kWhiteSplotched = 3, kGold = 4, kSalt = 5, kEvil = 99 };
// Variant.byId: "ByIdMap.sparse(Variant::id, values(), DEFAULT)"
constexpr i32 variant_of(i32 id) { return (id >= kBrown && id <= kSalt) || id == kEvil ? id : i32{kBrown}; }

constexpr u8 kJumpTicks = 15;                   // JUMP_DURATION_IN_TICKS
constexpr u8 kJumpDelay = 10, kPanicDelay = 3;  // JUMP_DELAY_TICKS, PANIC_JUMP_DELAY_TICKS
constexpr double kFleeSpeed = 2.2;              // FLEE_SPEED_MOD
constexpr i32 kMoreCarrotsDelay = 40;           // MORE_CARROTS_DELAY
constexpr attr::Modifier kEvilAttack{"minecraft:evil", 5.0, attr::kAddValue, attr::kAttackDamage};  // EVIL_ATTACK_POWER_MODIFIER

}  // namespace

struct Rabbit;
template <>
struct ClassCode<Rabbit> {
    using T = Game::MobTick;
    using Row = mobs::GoalRow;

    static RabbitOwn& of(ai::Mind& m) { return own<RabbitOwn>(m, mobs::kClassRabbit); }
    static i32 variant(const Game& g, u32 row) { return static_cast<i32>(g.ents_.shown(row, ed::rabbit::kType)); }
    static bool evil(const Game& g, u32 row) { return variant(g, row) == kEvil; }

    // ---- how it moves

    // The constructor: "setSpeedModifier(0.0)" - which has it want the place (0, 0, 0), at no speed, until its first tick is
    // over.
    static void made(Game&, ai::Mind& m) { ai::set_wanted_position(m, 0.0, 0.0, 0.0, 0.0); }

    // RabbitMoveControl.setWantedPosition: "if (rabbit.isInWater()) speedModifier = 1.5; super.setWantedPosition(x, y, z,
    // speedModifier); if (speedModifier > 0.0) nextJumpSpeed = speedModifier".
    static void wants(T& t, double x, double y, double z, double speed) {
        if (t.self.in_water) speed = 1.5;
        ai::set_wanted_position(t.mind, x, y, z, speed);
        if (speed > 0.0) of(t.mind).next_jump_speed = speed;
    }

    // Rabbit.setSpeedModifier: "getNavigation().setSpeedModifier(speed); moveControl.setWantedPosition(moveControl.getWantedX(),
    // moveControl.getWantedY(), moveControl.getWantedZ(), speed)".
    static void set_speed(T& t, double speed) {
        ai::nav_set_speed(t.way().nav, speed);
        wants(t, t.mind.wanted[0], t.mind.wanted[1], t.mind.wanted[2], speed);
    }

    // Rabbit.startJumping, and of setJumping(true): "playSound(getJumpSound(), getSoundVolume(), ((random.nextFloat() -
    // random.nextFloat()) * 0.2f + 1.0f) * 0.8f)".
    static void start_jumping(T& t) {
        t.mind.steer.jumping = true;
        const float up = t.next_float(), down = t.next_float();
        t.g.mob_play_sound(t.row, gen::sound::kEntityRabbitJump, 1.0f, ((up - down) * 0.2f + 1.0f) * 0.8f);
        RabbitOwn& o = of(t.mind);
        o.jump_duration = kJumpTicks, o.jump_ticks = 0;
    }

    // facePoint: "setYRot((float) (Mth.atan2(faceZ - getZ(), faceX - getX()) * 57.2957763671875) - 90.0f)"
    static void face(T& t, double x, double z) {
        t.self.yaw = static_cast<float>(phys::mth_atan2(z - t.self.z, x - t.self.x) * 57.2957763671875) - 90.0f;
    }

    // customServerAiStep. (Its navigation has ticked: what it told the move control it told a RabbitMoveControl.)
    static void step(T& t) {
        ai::Mind& m = t.mind;
        RabbitOwn& o = of(m);
        if (&t.way() == &m && !m.nav.done()) wants(t, m.wanted[0], m.wanted[1], m.wanted[2], m.nav.speed_modifier);
        if (o.jump_delay > 0) --o.jump_delay;
        if (UNLIKELY(o.more_carrots > 0)) o.more_carrots = std::max(o.more_carrots - static_cast<i32>(t.next_int(3)), 0);
        if (t.self.on_ground) {
            if (!o.was_on_ground) {
                m.steer.jumping = false;
                o.jump_delay = m.speed_modifier < kFleeSpeed ? kJumpDelay : kPanicDelay;  // setLandingDelay
            }
            if (UNLIKELY(evil(t.g, t.row)) && o.jump_delay == 0) leap_at_target(t);
            // "if (!jumpControl.wantJump()) { if (moveControl.hasWanted() && jumpDelayTicks == 0) ... }"
            if (!(m.bits & ai::kJumpWish) && m.move_op == ai::kMoveTo && o.jump_delay == 0) {
                double to[3] = {m.wanted[0], m.wanted[1], m.wanted[2]};
                if (!m.nav.done()) ai::nav_next_pos(m.nav, t.self, to);
                face(t, to[0], to[2]);
                start_jumping(t);
            }
        }
        o.was_on_ground = t.self.on_ground;
    }

    // ...of the killer rabbit: within four blocks of whom it is after it leaps, every time it may.
    static void leap_at_target(T& t) {
        Game& g = t.g;
        const u32 target = g.target_of(t.row, t.mind);
        if (target == kNone) return;
        const double x = g.ents_.x[target], y = g.ents_.y[target], z = g.ents_.z[target];
        const double dx = t.self.x - x, dy = t.self.y - y, dz = t.self.z - z;
        if (!(dx * dx + dy * dy + dz * dz < 16.0)) return;
        face(t, x, z);
        wants(t, x, y, z, t.mind.speed_modifier);
        start_jumping(t);
        // ("wasOnGround = true", which the end of the step says again.)
    }

    // RabbitMoveControl.tick: on the ground it goes nowhere, whatever it wants - and off it as fast as it was last told to.
    static void move_control(T& t) {
        ai::Mind& m = t.mind;
        if (t.self.on_ground && !m.steer.jumping && !(m.bits & ai::kJumpWish))
            set_speed(t, 0.0);
        else if (m.move_op == ai::kMoveTo || m.move_op == ai::kMoveJumping)
            set_speed(t, of(m).next_jump_speed);
        ai::move_control(m, t.self, t.g.world_);
    }

    // RabbitJumpControl.tick: "if (jump) { rabbit.startJumping(); jump = false; }" - what jumps goes on doing so until it has
    // come down. And what its jump of this tick is, if it makes one (getJumpPower, jumpFromGround: phys::Steer): nothing that
    // they ask changes until then.
    static void jump_control(T& t) {
        ai::Mind& m = t.mind;
        if (m.bits & ai::kJumpWish) {
            start_jumping(t);
            m.bits &= static_cast<u8>(~ai::kJumpWish);
        }
        if (!m.steer.jumping) return;
        u8 tenths = m.speed_modifier <= 0.6 ? 2 : 3;
        const double over = t.self.y + 0.5;
        if (!m.nav.done()) {  // ("this.navigation": its own, whatever it sits on)
            double at[3];
            ai::nav_next_pos(m.nav, t.self, at);
            if (at[1] > over) tenths = 5;
        }
        if (t.g.movers_[t.slot].body.horizontal_collision || m.wanted[1] > over) tenths = 5;
        m.steer.jump_tenths = tenths;
        m.steer.pushes_off = m.speed_modifier > 0.0;
        m.steer.pushes_up = t.g.age_of(t.row) < 0 ? 1 : 3;
    }

    // jumpFromGround, its end: "level().broadcastEntityEvent(this, (byte) 1)" - whoever sees it has it hop.
    static void jumped(Game& g, u32 row) { g.entity_event(row, 1); }

    // aiStep, behind super's: the hop is over fifteen ticks after it began, wherever it is by then.
    static bool after(Game&, u32, u32, ai::Mind& m) {
        RabbitOwn& o = of(m);
        if (o.jump_ticks != o.jump_duration) {
            ++o.jump_ticks;
            return true;
        }
        if (LIKELY(o.jump_duration == 0)) return false;
        o.jump_ticks = o.jump_duration = 0;
        m.steer.jumping = false;
        return true;
    }

    // ---- what it is

    // setVariant. The killer rabbit's goals are added to those of any other, and nothing takes them away again - nor its armor,
    // where a command makes it an ordinary one. (Vanilla adds them anew with each call: a killer out of an egg that says so is
    // made and then loaded, and has the four twice until its chunk is. Here they are there or not.)
    static void set_variant(Game& g, u32 row, i32 id) {
        if (UNLIKELY(id == kEvil)) {
            g.change_attribute(row, attr::kArmor, [](entity::Attributes& at, u32 s) { at.set_base(s, attr::kArmor, 8.0); });
            if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) m->absent = m->absent_targets = 0;
            g.change_attribute(row, attr::kAttackDamage, [](entity::Attributes& at, u32 s) {
                at.add_or_update_transient(s, attr::kAttackDamage, kEvilAttack);
            });
            // "if (!hasCustomName()) setCustomName(Component.translatable(Util.makeDescriptionId("entity", KILLER_BUNNY)))"
            if (entity::Cold& c = g.ents_.make_cold(row); c.name.empty()) {
                base::ByteBuf name;
                text::Text::translatable("entity.minecraft.killer_bunny").encode(name);
                c.name.assign(name.data, name.data + name.len);
                g.ents_.dirty[row] |= 1u << ed::entity::kCustomName;
            }
        } else {
            // "getAttribute(ATTACK_DAMAGE).removeModifier(EVIL_ATTACK_POWER_MODIFIER)": an attribute that is asked for is there
            // from then on, and saved.
            g.change_attribute(row, attr::kAttackDamage,
                               [](entity::Attributes& at, u32 s) { at.remove_modifier(s, attr::kAttackDamage, kEvilAttack.id); });
        }
        g.ents_.set_shown(row, ed::rabbit::kType, id);
    }

    // getRandomRabbitVariant: by the biome, "level.getRandom().nextInt(100)" - drawn of a golden one too.
    static i32 random_variant(Game& g, u32 row) {
        const u16 biome = g.biome_at(floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row]));
        const u32 drawn = g.random_int(100);
        if (listed(mobs::rabbit::kWhiteBiomes, biome)) return drawn < 80 ? kWhite : kWhiteSplotched;
        if (listed(mobs::rabbit::kGoldBiomes, biome)) return kGold;
        return drawn < 50 ? kBrown : drawn < 90 ? kSalt : kBlack;
    }

    // finalizeSpawn: every one of a group is as the first (RabbitGroupData) - which is drawn for each all the same -, and every
    // one behind the first a young one (AgeableMobGroupData(1.0f)).
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone) return;
        i32 id = random_variant(g, row);
        if (group.coat >= 0)
            id = group.coat;
        else
            group.kind = SpawnGroup::kAgeable, group.size = 0, group.baby_chance = 1.0f, group.coat = static_cast<i16>(id);
        set_variant(g, row, id);
        g.finalize_shared(slot, group, reason);
    }

    // getBreedOffspring: a coat of the biome's one time in twenty, else that of one of the two.
    static bool offspring(Game& g, u32 row, u32 partner, Game::Offspring& young) {
        i32 id = random_variant(g, row);
        if (g.random_int(20) != 0) id = variant(g, g.random_int(2) != 0 && partner != kNone ? partner : row);
        young.of_class[0] = id;
        return true;
    }
    static void born(Game& g, u32 row, const Game::Offspring& young) {
        set_variant(g, row, variant_of(static_cast<i32>(young.of_class[0])));
    }

    // applyImplicitComponent: RABBIT_VARIANT
    static void components(Game& g, u32 row, const item::ItemStack& stack) {
        if (const i32 id = Game::stack_id(stack, item::component::kRabbitVariant, kEvil + 1); id >= 0)
            set_variant(g, row, variant_of(id));
    }

    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        set_variant(g, row, variant_of(int_or(tag, "RabbitType", kBrown)));
        of(m).more_carrots = int_or(tag, "MoreCarrotTicks", 0);
    }
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        const i32 id = variant(g, row), carrots = own<RabbitOwn>(m, mobs::kClassRabbit).more_carrots;
        if (all || id != kBrown) w.put_int("RabbitType", id);
        if (all || carrots != 0) w.put_int("MoreCarrotTicks", carrots);
    }

    // ---- what is heard of the killer rabbit

    static u32 sound_source(const Game& g, u32 row) {
        return evil(g, row) ? cb::Sound::kSourceHostile : cb::Sound::kSourceNeutral;
    }

    static void attack_sound(Game& g, u32 row) {
        if (!evil(g, row)) return;
        const float up = g.random_float(), down = g.random_float();
        g.mob_play_sound(row, gen::sound::kEntityRabbitAttack, 1.0f, (up - down) * 0.2f + 1.0f);
    }

    // ---- its goals

    // RabbitPanicGoal.tick: "super.tick(); rabbit.setSpeedModifier(speedModifier)"
    static void panic_tick(T& t, const Row& row, void*) { set_speed(t, row.speed); }

    // RabbitAvoidEntityGoal.canUse: "rabbit.getVariant() != Variant.EVIL && super.canUse()"
    static bool avoid_can_use(T& t, const Row& row, void* state) {
        return LIKELY(!evil(t.g, t.row)) && Goals::avoid_can_use(t, row, state);
    }

    // RaidGardenGoal: "super(rabbit, 0.7f, 16)". Its isValidTarget: "state.is(BlockTags.SUPPORTS_CROPS) && wantsToRaid &&
    // !canRaid", and over it carrots that are ripe - "canRaid = true".
    static bool garden(world::BlockState s) { return listed(mobs::rabbit::kSupportsCrops, world::block_of(s)); }
    static bool ripe_above(T& t, BlockPos pos) {
        RabbitOwn& o = of(t.mind);
        if (!o.wants_to_raid || o.can_raid) return false;
        const world::BlockState crop = t.g.world_.block(pos.x, pos.y + 1, pos.z);
        if (!is_carrots(crop) || age_of_crop(crop) != kRipe) return false;
        o.can_raid = true;
        return true;
    }
    static constexpr BlockGoal kGarden{garden, ripe_above, 16};

    // CarrotBlock: "carrots", whose states are its ages in their order.
    static constexpr u32 kRipe = 7;  // CropBlock.MAX_AGE
    static bool is_carrots(world::BlockState s) { return world::block_of(s) == world::block_of(gen::block::kCarrots); }
    static u32 age_of_crop(world::BlockState s) { return static_cast<u32>(s - gen::block::kCarrots); }

    static bool raid_can_use(T& t, const Row& row, void* state) {
        MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        RabbitOwn& o = of(t.mind);
        if (s.next_start <= 0) {
            if (!t.g.mob_griefing_) return false;
            o.can_raid = false;
            o.wants_to_raid = o.more_carrots <= 0;  // wantsMoreFood
        }
        return Goals::move_to_block_can_use(t, row.n, s, kGarden);
    }
    static bool raid_can_continue(T& t, const Row&, void* state) {
        return of(t.mind).can_raid && Goals::move_to_block_can_continue(t, *static_cast<const MoveToBlockState*>(state), kGarden);
    }
    static void raid_start(T& t, const Row& row, void* state) {
        Goals::move_to_block_start(t, row.speed, *static_cast<MoveToBlockState*>(state));
    }

    // tick: it looks at what grows there, and where it stands by it, it bites: a carrot of the first age is gone, any other is
    // one age younger, in the crumbs and the sound of what it was.
    static void raid_tick(T& t, const Row& row, void* state) {
        MoveToBlockState& s = *static_cast<MoveToBlockState*>(state);
        Game& g = t.g;
        Goals::move_to_block_tick(t, row.speed, s, kGarden);
        ai::set_look_at(t.mind, s.at.x + 0.5, static_cast<double>(s.at.y + 1), s.at.z + 0.5, 10.0f,
                        static_cast<float>(t.self.max_head_x));
        if (!s.reached) return;
        RabbitOwn& o = of(t.mind);
        const BlockPos crop{s.at.x, s.at.y + 1, s.at.z};
        const world::BlockState there = g.world_.block(crop.x, crop.y, crop.z);
        if (o.can_raid && is_carrots(there)) {
            if (age_of_crop(there) == 0) {
                // "level.setBlock(cropsPos, AIR, 2); level.destroyBlock(cropsPos, true, rabbit)": which finds air, and does
                // nothing.
                g.set_block(crop, world::kAir, Game::kUpdateClients);
            } else {
                g.set_block(crop, static_cast<world::BlockState>(there - 1), Game::kUpdateClients);
                g.game_event(gen::game_event::kBlockChange, crop, g.ents_.by_slot(t.slot));
                if (const u32 self = g.ents_.by_slot(t.slot); self != kNone) g.destroy_block_event(self, crop, there);
            }
            o.more_carrots = kMoreCarrotsDelay;
            t.row = g.ents_.by_slot(t.slot);  // (a block that changes may have moved rows)
        }
        o.can_raid = false;
        s.next_start = 10;
    }
};

constinit const ClassHooks kHooksRabbit = {
    .step = ClassCode<Rabbit>::step,
    .move_control = ClassCode<Rabbit>::move_control,
    .jump_control = ClassCode<Rabbit>::jump_control,
    .jumped = ClassCode<Rabbit>::jumped,
    .after = ClassCode<Rabbit>::after,
    .sound_source = ClassCode<Rabbit>::sound_source,
    .attack_sound = ClassCode<Rabbit>::attack_sound,
    .made = ClassCode<Rabbit>::made,
    .finalize = ClassCode<Rabbit>::finalize,
    .offspring = ClassCode<Rabbit>::offspring,
    .born = ClassCode<Rabbit>::born,
    .loaded = ClassCode<Rabbit>::loaded,
    .write = ClassCode<Rabbit>::write,
    .components = ClassCode<Rabbit>::components,
};

constinit const GoalOps kGoalOpsRabbitPanic = {.can_use = Goals::panic_can_use,
                                               .can_continue = Goals::panic_can_continue,
                                               .start = Goals::panic_start,
                                               .stop = Goals::panic_stop,
                                               .tick = ClassCode<Rabbit>::panic_tick,
                                               .state_size = sizeof(PanicState)};
constinit const GoalOps kGoalOpsRabbitAvoidEntity = {.can_use = ClassCode<Rabbit>::avoid_can_use,
                                                     .can_continue = Goals::avoid_can_continue,
                                                     .start = Goals::avoid_start,
                                                     .stop = Goals::avoid_stop,
                                                     .tick = Goals::avoid_tick,
                                                     .state_size = sizeof(AvoidState)};
constinit const GoalOps kGoalOpsRaidGarden = {.can_use = ClassCode<Rabbit>::raid_can_use,
                                              .can_continue = ClassCode<Rabbit>::raid_can_continue,
                                              .start = ClassCode<Rabbit>::raid_start,
                                              .tick = ClassCode<Rabbit>::raid_tick,
                                              .state_size = sizeof(MoveToBlockState)};

}  // namespace server
