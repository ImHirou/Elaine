// SPDX-License-Identifier: GPL-3.0-or-later
// A sulfur cube (docs/conventions/mob-ai.md, "A class's hooks"): a cube that hurts nobody, and swallows a block - one that lies
// about, or that a hand or a dispenser gives it. With one in it it wants nothing any more: it is a ball, which is kicked, pushed
// and blown about, and which block it is says how far it flies, how it rolls and bounces, whether it floats, whether it burns who
// touches it, and whether it blows up (SulfurCubeArchetype: gen::mobs::sulfur_cube, made by tools/mcgen/mobs/sulfur_cube.py of
// the registry that clients are sent). Shears take the block out again.
//
// The rules are vanilla's, read from the 26.4 jar; each function names what it is of:
//   net.minecraft.world.entity.monster.cubemob.SulfurCube, and its SulfurCubeMobMoveControl, SulfurCubeLookControl,
//     SulfurCubeTemptGoal (TemptGoal.ForNonPathfinders, TemptGoal), SulfurCubeSearchForItemsGoal
//   net.minecraft.world.entity.SulfurCubeArchetype, with its ExplosionData, ContactDamage, KnockbackModifiers, SoundSettings
//   net.minecraft.core.dispenser.EquipSulfurCubeDispenseBehavior, IgniteDispenseBehavior.tryIgniteExplosiveEntities
// and elsewhere: what it has of every cube (mob_cubes.cpp: how it hops, its size, what it splits into), how it is kicked and
// pushed (sulfur_cube.hpp: `ball`), how a fluid bears it (phys: Kind::buoyant, by `body` below), its bucket
// (server/items/mob_buckets.cpp), that a lead holds one with a block in it alone (gen_leashes.py: kCanWithBody), its steps
// (gen_steps.py: kCube).
//
// What is NOT here: what its client makes of it - where a lead is tied to it (getLeashOffset), that who stands in one that holds
// a block picks what is outside of it (canBePickedFromInside), the goo it lands in.
#include "server/mobs/sulfur_cube.hpp"

#include "ai/control.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/mobs/cubes.hpp"
#include "server/records/criteria.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using item::ItemStack;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace it = proto::gen::item;
namespace snd = proto::gen::sound;
namespace tables = proto::gen::mobs::sulfur_cube;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u32 kMaxFuse = ed::sulfur_cube::kMaxFuse;
constexpr float kGuaranteedDrop = 2.0f;  // DropChances.PRESERVE_ITEM_DROP_CHANCE: Mob.setGuaranteedDrop
constexpr i32 kPickupTimer = 100;        // PICKUP_TIMER_DURATION
constexpr i32 kNotLit = -1;

// SulfurCubeTemptGoal, SulfurCubeSearchForItemsGoal: their fields. (Nothing scares a cube off: where the player stood is nobody's
// to ask.)
struct LuredState {
    u64 player;     // player (an entity handle)
    i32 calm_down;  // calmDown: how often it is asked until it may be tempted again
};
struct SeeksState {
    u64 item;  // targetItem (an entity handle)
};

const tables::Swallowed* row_of(const ItemStack& stack) {
    if (stack.empty()) return nullptr;
    const auto* const at = std::lower_bound(std::begin(tables::kSwallowed), std::end(tables::kSwallowed), stack.item(),
                                            [](const tables::Swallowed& s, u32 item) { return s.item < item; });
    return at != std::end(tables::kSwallowed) && at->item == stack.item() ? at : nullptr;
}
// matchingArchetypes(stack), as a row of kArchetypes: a block of the jar's is of one; what is of several, as data packs may have
// it, has a row of its own that is all of them (server/packs/read/archetypes.cpp); and what is of none - what a cube does not
// swallow, and a tag may give it all the same - is the first row.
u32 archetype_of(const ItemStack& stack) {
    const tables::Swallowed* const its = row_of(stack);
    return its ? its->archetype : 0;
}
// isSwallowableItem: "itemStack.is(ItemTags.SULFUR_CUBE_SWALLOWABLE)"
bool swallowable(const ItemStack& stack) {
    const tables::Swallowed* const its = row_of(stack);
    return its && its->swallowed;
}

// SulfurCubeArchetype.ExplosionData.power is any whole number that is not less than nought. (Vanilla sends its rays as far as one
// of two thousand million carries, and never comes back; no other blast has more than a charged creeper's.)
constexpr i32 kMostPower = 254;

SulfurCubeOwn& its(ai::Mind& m) { return own<SulfurCubeOwn>(m, mobs::kClassSulfurCube); }
const SulfurCubeOwn& its(const ai::Mind& m) { return own<SulfurCubeOwn>(m, mobs::kClassSulfurCube); }

}  // namespace

// ---------------------------------------------------------------------------- the block in it

bool SulfurCubeCode::has_block(const Game& g, u32 row) { return !g.equipment(row, eq::kBody).empty(); }

const SulfurCubeCode::Archetype& SulfurCubeCode::made_of(const Game& g, u32 row) {
    const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
    return tables::kArchetypes[m ? its(*m).archetype : 0];
}

bool SulfurCubeCode::young(const Game& g, u32 row) { return g.age_of(row) < 0; }  // isBaby

// "spawnAtLocation(level, itemStack, getAttachments().getAverage(EntityAttachment.PASSENGER))": on top of it. (Its type names no
// place for one: its height, as large as it is.)
bool SulfurCubeCode::drop_block(Game& g, u32 row, ItemStack block) {
    const double up =
        static_cast<double>(entity_type::kInfo[entity_type::kSulfurCube].height) * static_cast<double>(CubeCode::size(g, row));
    return g.spawn_item(std::move(block), g.ents_.x[row], g.ents_.y[row] + up, g.ents_.z[row], 10) != kNone;
}

// equipItem: a grown one takes one of `stack` in - what was in it lies on top of it - unless it holds one of the same item
// already, or is lit. It is left whoever kills it (setItemSlotAndDropWhenKilled). What the block makes of it comes with its next tick - or,
// where it had another, now.
bool SulfurCubeCode::swallows(Game& g, u32 row, const ItemStack& stack) {
    if (young(g, row) || primed(g, row)) return false;
    const u32 slot = g.ents_.slot[row];
    const ItemStack had = g.equipment(row, eq::kBody);
    if (!had.empty()) {
        if (had.item() == stack.item()) return false;
        drop_block(g, row, had);
        row = g.ents_.by_slot(slot);
    }
    g.equip_in_world(row, eq::kBody, stack.with_count(1));
    g.ents_.make_cold(row).drop_chance[eq::kBody] = kGuaranteedDrop;
    if (!had.empty()) {
        // "lastEquipmentItems = Util.makeEnumMap(EquipmentSlot.class, slot -> ItemStack.EMPTY); lastEquipmentItems.put(BODY,
        // swallowedItem); collectEquipmentChanges(lastEquipmentItems)"
        ItemStack last[eq::kCount], now[eq::kCount];
        last[eq::kBody] = had, now[eq::kBody] = g.equipment(row, eq::kBody);
        equipped(g, row, last, now);
        if (ai::Mind* m = g.mind_of(slot)) its(*m).archetype = its(*m).next;
        // (...all of which it finds once more with its next tick, which knows of no change yet: `changed` stays.)
        if (Game::Enchants::of_cubes(g)) Game::Enchants::block_out(g, row);
        acts(g, row, true, archetype_of(had));
        if ((row = g.ents_.by_slot(slot)) == kNone) return true;
    }
    g.mob_play_sound(row, snd::kEntitySulfurCubeAbsorb, 1.0f, 1.0f);
    return true;
}

// readyForShearing: "hasBodyItem() && !isPrimed()"
bool SulfurCubeCode::shears_ready(const Game& g, u32 row) { return has_block(g, row) && !primed(g, row); }

// shear: "setItemSlot(EquipmentSlot.BODY, ItemStack.EMPTY); if (spawnAtLocation(level, itemStackToShear, equipmentSpawnOffset)
// != null) { playSound(getEjectSound()); pickupTimer = 100; }" - in which it does not swallow it again.
void SulfurCubeCode::shear(Game& g, u32 row) {
    const u32 slot = g.ents_.slot[row];
    ItemStack block = g.equipment(row, eq::kBody);
    g.equip_in_world(row, eq::kBody, {});
    const bool lies = drop_block(g, row, std::move(block));
    if ((row = g.ents_.by_slot(slot)) == kNone || !lies) return;
    g.mob_play_sound(row, snd::kEntitySulfurCubeEject, 1.0f, 1.0f);
    if (ai::Mind* m = g.mind_of(slot)) its(*m).pickup_timer = kPickupTimer;
}

bool SulfurCubeCode::feed(Game& g, BlockPos at, const ItemStack& stack) {
    std::vector<u32> there;
    g.living_in_block(at, there);
    for (const u32 slot : there)
        if (const u32 row = g.ents_.by_slot(slot);
            row != kNone && g.ents_.type[row] == entity_type::kSulfurCube && swallows(g, row, stack))
            return true;
    return false;
}

// "entities = level.getEntitiesOfClass(SulfurCube.class, new AABB(pos), SulfurCube::canExplode); if (entities.isEmpty()) return
// false; return entities.getFirst().primeTime(false)" - which it is where the rule tnt_explodes lets it be.
bool SulfurCubeCode::light(Game& g, BlockPos at) {
    std::vector<u32> there;
    g.living_in_block(at, there);
    for (const u32 slot : there) {
        const u32 row = g.ents_.by_slot(slot);
        if (row == kNone || g.ents_.type[row] != entity_type::kSulfurCube || !can_explode(g, row)) continue;
        return prime(g, row, false);
    }
    return false;
}

// collectEquipmentChanges: one that has swallowed a block has no goals any more ("removeAllGoals(goal -> true); setSpeed(0.0f)"),
// one that has none again has all of them, made anew ("registerGoals()"); and what the old block gave its attributes goes
// (removeModifier), and what the new one gives them comes (addOrUpdateTransientModifier).
void SulfurCubeCode::equipped(Game& g, u32 row, const ItemStack* before, const ItemStack* now) {
    static const ItemStack kNothing;
    const ItemStack &was = before ? before[eq::kBody] : kNothing, &is = now[eq::kBody];
    if (LIKELY(item::matches(was, is))) return;  // "if (equipmentHasChanged(previous, current))"
    const u32 slot = g.ents_.slot[row];
    ai::Mind* const m = g.mind_of(slot);
    if (!m) return;
    SulfurCubeOwn& o = its(*m);
    if (!is.empty()) {
        if (was.empty()) {  // (of one that holds another block now there are none any more)
            T t = g.tick_of(slot, row, *m, g.kind_of(slot, row));
            g.remove_goals(t);
            // (Its MoveControl does nothing while there is a block in it: what it was told last - by a goal that was stopped just
            // now, it may be - it does when the block is out again, and it rests until then.)
            o.wanted = m->move_op, m->move_op = ai::kMoveWait;
        }
        ai::set_speed(*m, 0.0f);
    } else {
        g.register_goals(*m);
        m->move_op = static_cast<decltype(m->move_op)>(o.wanted);
    }
    const auto gifts = [](u32 archetype) {
        const Archetype& a = tables::kArchetypes[archetype];
        std::vector<item::Given> out;
        for (u32 i = a.given; i < a.given + a.given_count; ++i) {
            const tables::Given& given = tables::kGiven[i];
            out.push_back({given.attribute, given.id, given.amount, given.operation});
        }
        return out;
    };
    o.next = static_cast<u16>(archetype_of(is));
    // (As what is worn does it, and under the same bound: what one entity has of them.)
    g.change_worn_modifiers(row, gifts(archetype_of(was)), gifts(o.next));
    // (What the block does where it lies in the cube, and that the one before it does nothing any more: with its next tick, which
    // is when vanilla sees that it wears something else - whoever changed it may hold on to what a new block moves.)
    if (!o.changed) o.changed = true, o.had = static_cast<u16>(archetype_of(was));
    g.wake(slot);
}

// ---------------------------------------------------------------------------- what the block in it does where it goes

// onChangedBlock and, `put_in`, the end of collectEquipmentChanges: "for (effect : archetype.locationBasedEffects()) ...
// effect.effect().onChangedBlock(level, 1, itemInUse, this, position(), !active)" - of each archetype of what is in it now, and
// of what has just been put in only of those that the block before it (`had`, a row) was not of. Its row may be another behind
// it, or none: ice takes the place of water.
void SulfurCubeCode::acts(Game& g, u32 row, bool put_in, u32 had) {
    const auto places_of = [](u32 archetype) {
        const Archetype& a = tables::kArchetypes[archetype];
        return std::span(tables::kPlaces.data() + a.place, a.place_count);
    };
    const std::span<const tables::Place> places = places_of(archetype_of(g.equipment(row, eq::kBody)));
    if (LIKELY(places.empty())) return;
    const entity::Handle self = g.ents_.handle(row);
    const std::span<const tables::Place> before = put_in ? places_of(had) : std::span<const tables::Place>{};
    for (const tables::Place& p : places) {
        if (std::ranges::find(before, p.archetype, &tables::Place::archetype) != before.end()) continue;
        if (UNLIKELY(Game::Enchants::of_cubes(g))) {
            Game::Enchants::of_the_block(g, row, p.archetype, put_in);
        } else if (p.disk && g.stands_on_ground(row) && !(g.ents_.mounted(row) && g.is_passenger(row))) {
            g.lay_disk(row, java_int(static_cast<double>(p.radius)), p.offset, static_cast<world::BlockState>(p.state), p.event);
        }
        if ((row = g.ents_.resolve(self)) == kNone) return;
    }
}

// LivingEntity.baseTick's "if (isAlive() && ... && !Objects.equal(lastPos, pos)) { lastPos = pos; onChangedBlock(level, pos); }",
// and what detectEquipmentUpdates finds behind it. False: it is gone.
bool SulfurCubeCode::goes(Game& g, u32& row, ai::Mind& m) {
    const entity::Handle self = g.ents_.handle(row);
    SulfurCubeOwn& o = its(m);
    const i32 at[3] = {floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
    if (UNLIKELY(!o.placed || !std::ranges::equal(o.at, at)) && !g.dead_or_dying(row)) {
        o.placed = true;
        std::ranges::copy(at, o.at);
        acts(g, row, false, 0);
        if ((row = g.ents_.resolve(self)) == kNone) return false;
    }
    if (LIKELY(!o.changed)) return true;
    o.changed = false;
    if (Game::Enchants::of_cubes(g)) Game::Enchants::block_out(g, row);
    acts(g, row, true, o.had);
    return (row = g.ents_.resolve(self)) != kNone;
}

void SulfurCubeCode::lands(Game& g, u32 row) { acts(g, row, false, 0); }

// ---------------------------------------------------------------------------- what it takes up

// canPickUpLoot: "!hasBodyItem()"
bool SulfurCubeCode::picks_up(const Game& g, u32 row) { return !has_block(g, row); }

// canHoldItem: "getItemBySlot(BODY).isEmpty() && isSwallowableItem(itemStack) && !isBaby()"
Answer SulfurCubeCode::can_hold(const Game& g, u32 row, const ItemStack& stack) {
    return answer(!has_block(g, row) && swallowable(stack) && !young(g, row));
}

// pickUpItem: "if (canHoldItem(itemStack) && pickupTimer <= 0) { onItemPickup(entity); setItemSlot(BODY, itemStack.split(1));
// playSound(getAbsorbSound()); setGuaranteedDrop(BODY); take(entity, 1); }" - of a stack that lies there one. (Not Mob's: it is
// not one that stays for it - but for as long as it has the block: `persists`.)
bool SulfurCubeCode::pick_up(Game& g, u32 slot, u32 lies) {
    const u32 row = g.ents_.by_slot(slot);
    const ai::Mind* m = g.mind_of(slot);
    const ItemStack found = g.ents_.item[g.ents_.by_slot(lies)];
    if (!m || its(*m).pickup_timer > 0 || can_hold(g, row, found) != Answer::kYes) return false;
    g.item_picked_up(row, lies);
    g.equip_in_world(row, eq::kBody, found.with_count(1));
    g.mob_play_sound(row, snd::kEntitySulfurCubeAbsorb, 1.0f, 1.0f);
    g.ents_.make_cold(row).drop_chance[eq::kBody] = kGuaranteedDrop;
    g.take_item(row, lies, 1);
    return true;
}

// canDispenserEquipIntoSlot: "slot == EquipmentSlot.BODY" - what is worn there: a block goes into it by `feed`.
Answer SulfurCubeCode::dispenser_slot(const Game&, u32, u32 slot) { return answer(slot == eq::kBody); }

// canUseSlot: "slot != EquipmentSlot.BODY ? super.canUseSlot(slot) : isAlive() && !isBaby()"
Answer SulfurCubeCode::can_use_slot(const Game& g, u32 row, u32 slot) {
    return slot != eq::kBody ? Answer::kSuper : answer(!g.dead_or_dying(row) && !young(g, row));
}

// ---------------------------------------------------------------------------- its fuse

bool SulfurCubeCode::primed(const Game& g, u32 row) {
    const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
    return m && its(*m).fuse >= 0;
}

// canExplode: "explosionData.isPresent() && isAlive() && !isPrimed()"
bool SulfurCubeCode::can_explode(const Game& g, u32 row) { return made_of(g, row).fuse != 0 && g.alive(row) && !primed(g, row); }

// primeTime(imminent): "fuseTime = imminent ? PrimedTnt.getRandomShortFuse(fuse, getRandom()) : fuse;
// setPermanentlyInvulnerable(true); setFuse(fuseTime); entityData.set(MAX_FUSE, fuseTime); makeSound(SoundEvents.TNT_PRIMED);
// gameEvent(GameEvent.PRIME_FUSE)" - getRandomShortFuse: "random.nextInt(Math.max(1, fuse / 4)) + fuse / 8".
bool SulfurCubeCode::prime(Game& g, u32 row, bool imminent) {
    if (!can_explode(g, row) || !g.tnt_explodes_) return false;
    const i32 whole = made_of(g, row).fuse;
    const i32 fuse = imminent ? static_cast<i32>(g.random_int(static_cast<u32>(std::max(1, whole / 4)))) + whole / 8 : whole;
    g.ents_.make_cold(row).bits |= entity::cold::kInvulnerable;
    its(*g.mind_of(g.ents_.slot[row])).fuse = fuse;
    g.ents_.set_shown(row, kMaxFuse, fuse);
    g.make_sound(row, snd::kEntityTntPrimed);
    g.game_event_of(events::kPrimeFuse, row);
    return true;
}

// tick, ahead of "super.tick()": tickFuse - "if (fuse > 0) --fuse; if (explosionData.isEmpty()) return; if (fuse == 0) {...}":
// what is lit burns down whatever is in it, and goes off if that can -, primeWhenOnPoweredPosition - "if (canExplode() && level
// .getBestOwnOrNeighbourSignal(BlockPos.containing(position())) != 0) primeTime(false)" -; and what its equipment has changed to,
// which super's finds behind both.
bool SulfurCubeCode::before(Game& g, u32 slot, u32& row, ai::Mind& m) {
    SulfurCubeOwn& o = its(m);
    if (UNLIKELY(o.fuse > 0)) --o.fuse;
    if (UNLIKELY(tables::kArchetypes[o.archetype].fuse != 0)) {
        if (o.fuse == 0) {
            goes_off(g, slot);
            return false;
        }
        if (can_explode(g, row)) {
            const BlockPos here{floor_int(g.ents_.x[row]), floor_int(g.ents_.y[row]), floor_int(g.ents_.z[row])};
            if (g.own_or_neighbour_signal(here) != 0) prime(g, row, false);
        }
    }
    o.archetype = o.next;
    return goes(g, row, m);
}

// tickFuse's end: "dropLeash(); dead = true; if (getGameRules().get(TNT_EXPLODES)) level.explode(this, Explosion
// .getDefaultDamageSource(level, this), getPortalCooldown() > 0 ? PrimedTnt.USED_PORTAL_DAMAGE_CALCULATOR : null, getX(),
// getY(0.0625), getZ(), (float) power, causesFire, getGameRules().get(MOB_GRIEFING) ? ExplosionInteraction.TNT : NONE);
// triggerOnDeathMobEffects(level, RemovalReason.KILLED); discard()" - it is behind what it does itself, as a creeper is, and
// leaves nothing: no block, and no smaller ones (getSplitCount).
void SulfurCubeCode::goes_off(Game& g, u32 slot) {
    g.let_go(slot, true);
    u32 row = g.ents_.by_slot(slot);
    if (g.tnt_explodes_) {
        const Archetype& a = made_of(g, row);
        Game::Blast blast = Game::tnt_blast();
        blast.by_source = true;
        blast.fire = a.causes_fire;
        blast.keeps_blocks = !g.mob_griefing_;
        const entity::Cold* const cold = g.ents_.cold(row);
        blast.spares_portals = cold && cold->portal_cooldown > 0;
        const double y = g.ents_.y[row] + static_cast<double>(g.size_of(row).height) * 0.0625;
        g.explode(g.ents_.x[row], y, g.ents_.z[row], static_cast<float>(std::min(a.power, kMostPower)), slot, &blast);
        if ((row = g.ents_.by_slot(slot)) == kNone) return;
    }
    g.effects_of_the_dead(row, true);
    if (g.ents_.by_slot(slot) != kNone) g.remove_entity(slot);
}

// ---------------------------------------------------------------------------- what is done to it

// hurtServer: what burns it lights what is in it, an explosion too - with less of a fuse -; and most of what hurts others only
// kicks one that has a block in it (#sulfur_cube_with_block_immune_to) - which is a hit to whoever dealt it, and none to itself.
bool SulfurCubeCode::hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
    if (has_block(g, row)) {
        if (can_explode(g, row)) {
            // "source.is(IS_FIRE) || source.getDirectEntity() instanceof AbstractArrow projectile && projectile.isOnFire()"
            const u32 direct = source.direct == entity::kNoEntity ? kNone : g.ents_.by_slot(source.direct);
            const bool burning = direct != kNone && g.is_shot(source.direct) && Game::arrow_kind(g.shots_[source.direct].kind) &&
                                 g.on_fire(direct);
            if (source.is(dmg::kTagIsFire) || burning)
                prime(g, row, false);
            else if (source.is(dmg::kTagIsExplosion))
                prime(g, row, true);
        }
        if (source.is(dmg::kTagSulfurCubeWithBlockImmuneTo)) {
            if (!source.is(dmg::kTagNoKnockback)) g.default_knockback(row, source, damage);  // dealDefaultKnockback
            return true;
        }
    }
    return g.hurt_living(row, source, damage);
}

// knockback, of one with a block in it that somebody is behind: ball::kicked. (Else LivingEntity's.)
bool SulfurCubeCode::knockback(Game& g, u32 row, double& power, double& xd, double& zd, const Game::Thrown& by) {
    if (!by.source || by.source->cause == entity::kNoEntity || !has_block(g, row)) return true;
    const u32 who = g.ents_.by_slot(by.source->cause);
    if (who == kNone) return true;
    const Archetype& a = made_of(g, row);
    const entity::Store& e = g.ents_;
    const u32 slot = e.slot[row];
    ball::Blow blow{};
    blow.eyes[0] = blow.feet[0] = e.x[who], blow.eyes[2] = blow.feet[2] = e.z[who];
    blow.feet[1] = e.y[who], blow.eyes[1] = e.y[who] + static_cast<double>(g.size_of(who).eyes);
    g.look_of(who, e.yaw[who], blow.look);
    blow.at[0] = e.x[row], blow.at[1] = e.y[row], blow.at[2] = e.z[row];
    const world::Aabb box = g.box_of(row);
    for (u32 i = 0; i < 3; ++i) blow.centre[i] = box.min[i] + 0.5 * (box.max[i] - box.min[i]);  // Mth.lerp(0.5, min, max)
    blow.height = g.size_of(row).height;
    blow.horizontal = a.horizontal_power, blow.vertical = a.vertical_power;
    blow.resistance = e.attrs.value(slot, attr::kKnockbackResistance);
    blow.power = power, blow.damage = by.damage, blow.from_effect = by.from_effect;
    double vel[3] = {e.vx[row], e.vy[row], e.vz[row]};
    ball::kicked(blow, xd, zd, vel);
    g.ents_.vx[row] = vel[0], g.ents_.vy[row] = vel[1], g.ents_.vz[row] = vel[2];
    g.ents_.flags[row] |= entity::flag::kNeedsSync;
    g.wake(slot);
    g.mob_play_sound(row, a.hit_sound, 1.0f, 1.0f);
    return false;
}

// isInvulnerableToPiercingWeapon: "super.isInvulnerableToPiercingWeapon() && !isPrimed()"
bool SulfurCubeCode::spear_proof(const Game& g, u32 row) { return !primed(g, row); }

// canFreeze: "hasBodyItem() ? false : super.canFreeze()"
bool SulfurCubeCode::freezes(const Game& g, u32 row) { return !has_block(g, row); }

// playerTouch, behind super's - which hurts nobody (canDealDamage: "return false") -: playerPush.
void SulfurCubeCode::touched(Game& g, u32 row, u32 pi) {
    if (!has_block(g, row)) return;
    const u32 slot = g.ents_.slot[row];
    const bool rides = g.is_passenger(pi);
    const u32 pusher = rides ? g.ents_.by_slot(g.ents_.riding.root(g.ents_.slot[pi])) : pi;  // getRootVehicle
    if (UNLIKELY(rides)) g.ask_known_speeds();  // (what no player steers has it noted from now on)
    const std::array<double, 3> known = g.known_speed(pi);
    ball::Shove shove{};
    shove.by[0] = g.ents_.x[pusher], shove.by[1] = g.ents_.y[pusher], shove.by[2] = g.ents_.z[pusher];
    shove.by_height = g.size_of(pusher).height;
    shove.rides = rides;
    shove.speed = std::sqrt(known[0] * known[0] + known[1] * known[1] + known[2] * known[2]);
    shove.at[0] = g.ents_.x[row], shove.at[1] = g.ents_.y[row], shove.at[2] = g.ents_.z[row];
    shove.height = g.size_of(row).height;
    shove.on_ground = (g.ents_.flags[row] & entity::flag::kOnGround) != 0;
    shove.resistance = g.ents_.attrs.value(slot, attr::kKnockbackResistance);
    double add[3];
    if (!ball::shoved(shove, add)) return;
    g.ents_.flags[row] |= entity::flag::kNeedsSync;
    // "soundSettings.pushSound().ifPresent(pushSound -> { if (pushVelocity.lengthSqr() > (double) (threshold * threshold) &&
    // pushSoundCooldown <= 0) { pushSoundCooldown = (int) (soundSettings.pushSoundCooldown() * 20.0f);
    // playSound(pushSound.value()); } })"
    const Archetype& a = made_of(g, row);
    const double hard = add[0] * add[0] + add[1] * add[1] + add[2] * add[2];
    ai::Mind* const m = g.mind_of(slot);
    if (m && a.push_sound != mobs::kNoSound && its(*m).push_sound_cooldown <= 0 &&
        hard > static_cast<double>(a.push_sound_impulse_threshold * a.push_sound_impulse_threshold)) {
        its(*m).push_sound_cooldown = java_int(static_cast<double>(a.push_sound_cooldown * 20.0f));
        g.mob_play_sound(row, a.push_sound, 1.0f, 1.0f);
    }
    if (hard > 0.0) g.push(row, add[0], add[1], add[2]);  // addDeltaMovement (one that is not moved is not woken)
    burns(g, row, pi);
}

// doPush(entity): "super.doPush(entity); applyContactDamage(entity)"
void SulfurCubeCode::pushes(Game& g, u32 row, u32 other) { burns(g, row, other); }

// applyContactDamage: "for (ContactDamage damage : contactDamages) { damageSource = damage.attributeToSource() || entity
// instanceof Player ? this : null; entity.hurtServer(serverLevel, new DamageSource(damage.damageType(), damageSource),
// damage.amount().sample(getRandom())); }" - of the one block of the jar's that is hot there is no draw.
void SulfurCubeCode::burns(Game& g, u32 row, u32 whom) {
    const Archetype& a = made_of(g, row);
    if (LIKELY(a.touch_count == 0)) return;
    struct Dice {
        Game& g;
        float next_float() { return g.random_float(); }
        double next_double() { return g.random_double(); }
    } dice{g};
    const u32 cube = g.ents_.slot[row];
    const entity::Handle hurt = g.ents_.handle(whom);
    for (u32 i = a.touch; i < a.touch + a.touch_count; ++i) {
        const tables::Touch& touch = tables::kTouches[i];
        if ((whom = g.ents_.resolve(hurt)) == kNone) return;  // (what hurt it last may have been its end)
        entity::DamageSource source;
        source.type = touch.type;
        if (touch.by_the_cube || whom < g.players_.size()) source.cause = source.direct = cube;
        g.hurt(whom, source, ball::sample(dice, touch));
    }
}

// ---------------------------------------------------------------------------- how it lives, and what it is in

// requiresCustomPersistence: "super.requiresCustomPersistence() || hasBodyItem() || fromBucket()"
bool SulfurCubeCode::persists(const Game& g, u32 row) {
    const entity::Cold* c = g.ents_.cold(row);
    return has_block(g, row) || (c && c->from_bucket);
}

// What the physics go by of it: getFluidJumpThreshold - "(double) getBbHeight() * 0.2" -; and of one with a block in it maxUpStep
// - nought: it climbs nothing -, omnidirectionalAirMover, and travelInFluid, where what is in it floats: "vibeAmount = 0.2f *
// Mth.sin((double) ((float) tickCount * 0.4f))".
void SulfurCubeCode::body(const Game& g, u32 row, phys::Kind& k) {
    CubeCode::body(g, row, k);
    k.jump_threshold = static_cast<double>(k.height) * 0.2;
    const bool ball = has_block(g, row);
    if (ball) k.max_up_step = 0.0f;
    k.all_ways = ball;
    k.air_drag = ball ? 0.91f : 0.98f;  // LivingEntity.getAirDrag
    k.buoyant = ball && made_of(g, row).buoyant;
    if (LIKELY(!k.buoyant)) return;
    const i32 ticks = static_cast<i32>(g.tick_count_in_turn(g.ents_.slot[row]));
    k.bobs = 0.2f * phys::mth_sin(static_cast<double>(static_cast<float>(ticks) * 0.4f));
}

void SulfurCubeCode::made(Game& g, ai::Mind& m) {
    CubeCode::made(g, m);
    its(m).fuse = kNotLit;
}

// setSize(size, updateHealth) of whatever is said to be so large: "super.setSize(size, updateHealth); if (updateHealth && size ==
// 1 && !isBaby()) setBaby(true)".
void SulfurCubeCode::set_size(Game& g, u32 row, i32 size) {
    CubeCode::set_size(g, row, size, true);
    if (size == 1 && !young(g, row)) g.set_age(row, Game::baby_start_age(entity_type::kSulfurCube));
}

// finalizeSpawn: AgeableMob's - of those that come together every one behind the first is a young one on a draw in twenty -, then
// AbstractCubeMob's: setSpawnSize - "if (isBaby()) setSize(1, true); else setSize(2, true)".
void SulfurCubeCode::finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
    CubeCode::comes_by_itself(g, slot, reason);
    g.finalize_shared(slot, group, reason);
    if (const u32 row = g.ents_.by_slot(slot); row != kNone) set_size(g, row, young(g, row) ? 1 : 2);
}

// ageBoundaryReached: "super.ageBoundaryReached(); if (!isBaby()) setSize(2, true)"
void SulfurCubeCode::aged(Game& g, u32 row, bool was_baby) {
    if (was_baby) set_size(g, row, 2);
}

// readAdditionalSaveData: "pickupTimer = input.getIntOr("pickup_timer", 0); setFromBucket(..); setFuse(input.getIntOr("fuse",
// -1)); entityData.set(MAX_FUSE, getFuse())"
void SulfurCubeCode::loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
    CubeCode::loaded(g, row, m, tag);
    SulfurCubeOwn& o = its(m);
    o.pickup_timer = int_or(tag, "pickup_timer", 0);
    o.fuse = int_or(tag, "fuse", kNotLit);
    g.ents_.set_shown(row, kMaxFuse, o.fuse);
}

void SulfurCubeCode::write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
    CubeCode::write(g, row, m, w, all);
    const SulfurCubeOwn& o = its(m);
    if (all || o.pickup_timer != 0) w.put_int("pickup_timer", o.pickup_timer);
    if (all || o.fuse != kNotLit) w.put_int("fuse", o.fuse);
}

// getHurtSound, getDeathSound: "isTiny() ? SULFUR_CUBE_SMALL_HURT : SULFUR_CUBE_HURT" - `sound`, of the tables, is the small
// one's.
u32 SulfurCubeCode::hurt_sound(const Game& g, u32 row, const entity::DamageSource&, bool death, u32 sound) {
    if (CubeCode::size(g, row) <= 1) return sound;
    return death ? snd::kEntitySulfurCubeDeath : snd::kEntitySulfurCubeHurt;
}

// ---------------------------------------------------------------------------- its mind

// customServerAiStep: "if (pickupTimer > 0) --pickupTimer; if (pushSoundCooldown > 0) --pushSoundCooldown"
void SulfurCubeCode::step(T& t) {
    SulfurCubeOwn& o = its(t.mind);
    if (o.pickup_timer > 0) --o.pickup_timer;
    if (o.push_sound_cooldown > 0) --o.push_sound_cooldown;
}

// SulfurCubeMobMoveControl.tick: "if (!mob.hasBodyItem()) super.tick()"
void SulfurCubeCode::move_control(T& t) {
    if (LIKELY(!has_block(t.g, t.row))) return CubeCode::move_control(t);
    // (Nobody tells it anything but the lead it is on, whose way it goes: that, too, is for when the block is out.)
    if (UNLIKELY(t.mind.move_op != ai::kMoveWait)) its(t.mind).wanted = t.mind.move_op, t.mind.move_op = ai::kMoveWait;
}

// SulfurCubeLookControl.tick: one with a block in it lies on one of its sides - "closeAngle = Mth.wrapDegrees90(getYRot());
// setYRot(getYRot() - closeAngle); setYHeadRot(getYRot())".
void SulfurCubeCode::look_control(T& t) {
    if (LIKELY(!has_block(t.g, t.row))) return ai::look_control(t.mind, t.self, false, &t.way().nav);
    if (const float yaw = t.self.yaw - ball::past_quarter(t.self.yaw); std::isfinite(yaw)) t.self.yaw = yaw;  // Entity.setYRot
    t.self.head_yaw = t.self.yaw;
}

// AbstractCubeMob.tick's tail. (One that floats is borne up and down where it lies, by its ticks: it does not rest in a fluid.)
bool SulfurCubeCode::after(Game& g, u32 slot, u32 row, ai::Mind& m) {
    const bool more = CubeCode::after(g, slot, row, m);
    const phys::Body& b = g.movers_[slot].body;
    return more || (UNLIKELY(b.in_water || b.lava_height > 0) && has_block(g, row) && made_of(g, row).buoyant);
}

// TemptGoal.canUse, with the range and the players of any (TEMPT_TARGETING, shouldFollow); what tempts it is what it eats while
// it is young, and any block it swallows else: "itemStack -> isBaby() ? itemStack.is(ItemTags.SULFUR_CUBE_FOOD) :
// isSwallowableItem(itemStack)". Nothing scares it (canScare: false), so it goes on for as long as this is so.
bool SulfurCubeCode::lured_can_use(T& t, const Row&, void* state) {
    LuredState& s = *static_cast<LuredState*>(state);
    if (s.calm_down > 0) {
        --s.calm_down;
        return false;
    }
    Game& g = t.g;
    Game::Targeting how;
    how.range = g.ents_.attrs.value(t.slot, attr::kTemptRange);
    how.line_of_sight = false;
    const bool eats = young(g, t.row);
    const auto likes = [&](const ItemStack& held) {
        return !held.empty() && (eats ? is_food(t.type, held.item()) : swallowable(held));
    };
    const u32 found = g.nearest_player(t, how, t.self.x, t.self.y, t.self.z, [&](u32 pi) {
        return likes(g.equipment(pi, eq::kMainhand)) || likes(g.equipment(pi, eq::kOffhand));
    });
    s.player = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

// TemptGoal.stop, with the stopNavigation of SulfurCubeTemptGoal: "cubeMobMoveControl.setWantedMovement(0.0)".
void SulfurCubeCode::lured_stop(T& t, const Row&, void* state) {
    LuredState& s = *static_cast<LuredState*>(state);
    s.player = 0;
    CubeCode::wants(t, 0.0);
    s.calm_down = ai::reduced_tick_delay(100);
}

// TemptGoal.tick: within a block of the player (stopDistance) it hops where it is; else navigateTowards:
// "mob.lookAt(player, 10.0f, 10.0f); cubeMobMoveControl.setDirection(mob.getYRot(), true)" - it is CubeMobKeepOnJumpingGoal that
// has it go on.
void SulfurCubeCode::lured_tick(T& t, const Row&, void* state) {
    Game& g = t.g;
    const u32 player = g.ents_.resolve(static_cast<LuredState*>(state)->player);
    if (player == kNone) return;  // (gone since the selector last asked: it asks again before the next tick)
    const double px = g.ents_.x[player], py = g.ents_.y[player], pz = g.ents_.z[player], eyes = g.eye_y(player);
    ai::set_look_at(t.mind, px, eyes, pz, static_cast<float>(t.self.max_head_y + 20), static_cast<float>(t.self.max_head_x));
    const double dx = t.self.x - px, dy = t.self.y - py, dz = t.self.z - pz;
    if (dx * dx + dy * dy + dz * dz < 1.0 * 1.0) return CubeCode::wants(t, 0.0);
    CubeCode::look_at(t.self, px - t.self.x, eyes - t.self.eye_y(), pz - t.self.z);
    CubeCode::heads_for(t, t.self.yaw, true);
}

// SulfurCubeSearchForItemsGoal: a grown one that may swallow again turns to the nearest item within eight blocks of it that it
// would - "ALLOWED_ITEMS: e -> !e.hasPickUpDelay() && e.isAlive() && isSwallowableItem(e.getItem())" -, and hops there.
bool SulfurCubeCode::seeks_can_use(T& t, const Row&, void* state) {
    Game& g = t.g;
    if (LIKELY(g.item_slot_.empty()) || young(g, t.row) || its(t.mind).pickup_timer > 0) return false;
    const world::Aabb area = world::inflated(g.box_of(t.row), 8.0, 8.0, 8.0);
    constexpr double kHalf = 0.125;  // (the cells are by where an item stands; its box reaches half its width further)
    u32 found = kNone;
    double best = -1.0;
    g.item_grid_.for_each(Game::item_cell_of(area.min[0] - kHalf), Game::item_cell_of(area.min[2] - kHalf),
                          Game::item_cell_of(area.max[0] + kHalf), Game::item_cell_of(area.max[2] + kHalf), [&](u32 lies) {
                              const u32 row = g.ents_.by_slot(lies), k = g.item_of_slot_[lies];
                              if (row == kNone || k == kNone || !world::intersects(area, g.box_of(row))) return;
                              // hasPickUpDelay, which its own tick counts down: ahead of the cube's in this pass, or behind it
                              const u64 ticked = g.entity_tick_ + (g.movers_[lies].order < g.movers_[t.slot].order ? 1 : 0);
                              if (g.item_pickup_[k] > static_cast<i64>(std::max(g.item_born_[k], ticked))) return;
                              if (!swallowable(g.ents_.item[row])) return;
                              // "entity.distanceToSqr(x, y, z)"
                              const double dx = g.ents_.x[row] - t.self.x, dy = g.ents_.y[row] - t.self.y,
                                           dz = g.ents_.z[row] - t.self.z;
                              const double d = dx * dx + dy * dy + dz * dz;
                              if (best == -1.0 || d < best) best = d, found = row;
                          });
    static_cast<SeeksState*>(state)->item = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}
void SulfurCubeCode::seeks_tick(T& t, const Row&, void* state) {
    Game& g = t.g;
    const u32 item = g.ents_.resolve(static_cast<SeeksState*>(state)->item);
    if (item == kNone) return;
    const world::Aabb box = g.box_of(item);  // Mob.lookAt, of what does not live: the middle of its box
    CubeCode::look_at(t.self, g.ents_.x[item] - t.self.x, (box.min[1] + box.max[1]) / 2.0 - t.self.eye_y(),
                      g.ents_.z[item] - t.self.z);
    CubeCode::heads_for(t, t.self.yaw, true);
}

constinit const GoalOps kGoalOpsSulfurCubeTempt = {.can_use = SulfurCubeCode::lured_can_use,
                                                   .stop = SulfurCubeCode::lured_stop,
                                                   .tick = SulfurCubeCode::lured_tick,
                                                   .state_size = sizeof(LuredState)};
constinit const GoalOps kGoalOpsSulfurCubeSearchForItems = {
    .can_use = SulfurCubeCode::seeks_can_use, .tick = SulfurCubeCode::seeks_tick, .state_size = sizeof(SeeksState)};

// ---------------------------------------------------------------------------- a hand on it

// mobInteract. A young one is asked for its food alone - and, by AgeableMob's, for the flower that keeps it young -; one that is
// lit for nothing at all.
bool SulfurCubeCode::interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
    const Game::Player& p = g.players_[pi];
    const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];  // (a copy: it changes)
    const u32 slot = g.ents_.slot[row];
    if (young(g, row)) {
        if (held.empty() || !is_food(mobs::kMobs[mobs::kMobOf[g.ents_.type[row]]], held.item()) || !g.can_age_up(row))
            return false;
        const i32 age = g.age_of(row);
        g.use_up_food(row, pi, hand);  // usePlayerItem
        // "ageUp(getSpeedUpSecondsWhenFeeding(-age), true); playEatingSound()": a tenth of what it lacks
        g.age_up(row, static_cast<i32>(static_cast<float>(java_sub(0, age) / 20) * 0.1f), true);
        if ((row = g.ents_.by_slot(slot)) != kNone) g.make_sound(row, snd::kEntitySmallSulfurCubeEat);
        used = Game::Used::kSuccess;
        return true;
    }
    used = Game::Used::kPass;
    if (primed(g, row)) return true;
    if (held.empty()) return false;
    const u32 item = held.item();
    if ((item == it::kFlintAndSteel || item == it::kFireCharge) && can_explode(g, row)) {
        if (!g.tnt_explodes_) {
            g.system_message(pi, text::Text::translatable("block.minecraft.tnt.disabled"), true);  // sendOverlayMessage
            return true;
        }
        prime(g, row, false);
        // (Heard from the middle of the block it is in.)
        const double x = std::floor(g.ents_.x[row]) + 0.5, y = std::floor(g.ents_.y[row]) + 0.5, z = std::floor(g.ents_.z[row]) + 0.5;
        if (item == it::kFlintAndSteel) {  // FlintAndSteelItem.playSound(level, blockPosition(), player.getSoundSource())
            g.play_sound(snd::kItemFlintandsteelUse, cb::Sound::kSourcePlayers, x, y, z, 1.0f, g.random_float() * 0.4f + 0.8f);
            g.hurt_and_break(pi, hand, 1);
        } else {  // FireChargeItem.playSound(level, blockPosition())
            const float higher = g.random_float();
            g.play_sound(snd::kItemFirechargeUse, cb::Sound::kSourceBlocks, x, y, z, 1.0f, (higher - g.random_float()) * 0.2f + 1.0f);
            g.consume(pi, hand);
        }
        // "player.awardStat(Stats.ITEM_USED.get(heldItem.getItem()))", of the stack as that has left it: of the last charge, and
        // of flint and steel that broke, it is air that was used.
        g.award_stat(pi, stat::used((hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand]).item()));
        used = Game::Used::kSuccessServer;
        return true;
    }
    if (item == it::kShears && shears_ready(g, row)) {
        const ItemStack taken = g.equipment(row, eq::kBody);
        shear(g, row);
        g.mob_sheared(slot, pi);
        g.hurt_and_break(pi, hand, 1);
        Game::Criteria::player_sheared_equipment(g, pi, taken, g.ents_.by_slot(slot));
        used = Game::Used::kSuccess;
        return true;
    }
    if (swallowable(held)) {
        // (What the stack says is kept with the cube, and is its holder's to pay for.)
        if (!g.may_use(pi, held)) {
            used = Game::Used::kFail;
        } else if (swallows(g, row, held)) {
            g.consume(pi, hand);
            if ((row = g.ents_.by_slot(slot)) != kNone) g.game_event_of(events::kEntityInteract, row);
            used = Game::Used::kSuccessServer;
        }
        return true;
    }
    used = g.take_into_bucket(pi, row, hand,
                              held);  // "Bucketable.bucketMobPickup(player, hand, this).orElse(super.mobInteract(..))"
    return used != Game::Used::kPass;
}

constinit const ClassHooks kHooksSulfurCube = {.before = SulfurCubeCode::before,
                                               .step = SulfurCubeCode::step,
                                               .move_control = SulfurCubeCode::move_control,
                                               .look_control = SulfurCubeCode::look_control,
                                               .after = SulfurCubeCode::after,
                                               .hurt_sound = SulfurCubeCode::hurt_sound,
                                               .hurt = SulfurCubeCode::hurt,
                                               .knockback = SulfurCubeCode::knockback,
                                               .spear_proof = SulfurCubeCode::spear_proof,
                                               .brightness = CubeCode::brightness,
                                               .breathes_water = SulfurCubeCode::has_block,
                                               .freezes = SulfurCubeCode::freezes,
                                               .persists = SulfurCubeCode::persists,
                                               .touched = SulfurCubeCode::touched,
                                               .pushes = SulfurCubeCode::pushes,
                                               .made = SulfurCubeCode::made,
                                               .finalize = SulfurCubeCode::finalize,
                                               .body = SulfurCubeCode::body,
                                               .aged = SulfurCubeCode::aged,
                                               .loaded = SulfurCubeCode::loaded,
                                               .write = SulfurCubeCode::write,
                                               .interact = SulfurCubeCode::interact,
                                               .picks_up = SulfurCubeCode::picks_up,
                                               .can_hold = SulfurCubeCode::can_hold,
                                               .pick_up = SulfurCubeCode::pick_up,
                                               .dispenser_slot = SulfurCubeCode::dispenser_slot,
                                               .can_use_slot = SulfurCubeCode::can_use_slot,
                                               .equipped = SulfurCubeCode::equipped};

}  // namespace server
