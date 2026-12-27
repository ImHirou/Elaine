// SPDX-License-Identifier: GPL-3.0-or-later
// Raids: what a dimension has of them, how one goes, and who is of it (docs/conventions/raids.md is the rule of this file).
// Ports, each function named for the method it follows, read from the 26.3 jar (tools/mcgen/gen_raids.py holds them to it):
//   net.minecraft.world.entity.raid.Raids    tick, createOrExtendRaid, getNearbyRaid, canJoinRaid
//   net.minecraft.world.entity.raid.Raid     tick and all it calls: the waves, their leader, where they come, the horn, the bar
//   net.minecraft.world.entity.raid.Raider, PatrollingMonster: what every raider is beside its class's own - of a wave, a leader
//                                            with its banner, one that patrols
//   Vindicator.applyRaidBuffs, Pillager.applyRaidBuffs (those of the others do nothing)
// The goals of raiders are goals_raid.cpp's; what brings a patrol is spawner_patrols.cpp's.
//
// What is NOT here: /raid, which a server registers only for a developer (RaidCommand: SharedConstants.DEBUG_DEV_COMMANDS); the
// debug subscription minecraft:raids.
#include "server/mobs/raids.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <limits>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "nbt/snbt.hpp"
#include "phys/mth.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/goals.hpp"
#include "server/mobs/pickup.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/records/criteria.hpp"
#include "text/text.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace equip = item::equip;
namespace fx = proto::gen::effect;
namespace raids = proto::gen::raids;

namespace {

constexpr u32 kNone = entity::kNone;

std::vector<u8> encoded(const text::Text& t) {  // as a bar holds its name (boss_bars.hpp)
    base::ByteBuf bytes;
    t.encode(bytes);
    return {bytes.data, bytes.data + bytes.len};
}

// Mth.clamp(value, 0.0f, 1.0f): a NaN - the health of nobody over none - is one after it.
constexpr float clamp_unit(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

}  // namespace

std::vector<u8> raid_name(i32 left) {
    text::Text name = text::Text::translatable("event.minecraft.raid");
    if (left > 0)
        name.append(text::Text::literal(" - "))
            .append(text::Text::translatable("event.minecraft.raid.raiders_remaining").arg(left));
    return encoded(name);
}

// ---------------------------------------------------------------------------- what is asked of raids

// Raids.getNearbyRaid(pos, 9216): of those that are active - the first of two as near.
Raid* Game::raid_at(BlockPos pos) const {
    Raid* closest = nullptr;
    double best = Raid::kReachSqr;
    for (const std::unique_ptr<Raid>& r : raids_) {
        const double distance = r->distance_sqr(pos);
        if (r->active && distance < best) closest = r.get(), best = distance;
    }
    return closest;
}

Raid* Game::raid_by_id(i32 id) const {
    if (LIKELY(id == 0)) return nullptr;
    for (const std::unique_ptr<Raid>& r : raids_)
        if (r->id == id) return r.get();
    return nullptr;
}

// ---------------------------------------------------------------------------- what is asked of a raider

RaiderOwn* Game::raider_own(u32 row) const {
    ai::Mind* m = mind_of(ents_.slot[row]);
    return m && is_a(*m, mobs::kClassRaider) ? &own<RaiderOwn>(*m, mobs::kClassRaider) : nullptr;
}

i32 Game::raid_id(u32 row) const {
    const RaiderOwn* o = raider_own(row);
    return o ? o->raid : 0;
}

Raid* Game::raid_of(u32 row) const { return raid_by_id(raid_id(row)); }

bool Game::has_active_raid(u32 row) const {
    const Raid* r = raid_of(row);
    return r && r->active;
}

bool Game::has_raid(u32 row) const {
    return raid_id(row) != 0 || raid_at({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])}) != nullptr;
}

// Raids.canJoinRaid(raider): "raider.isAlive() && raider.canJoinRaid() && raider.getNoActionTime() <= 2400"
bool Game::may_join_raid(u32 row) const {
    const ai::Mind* m = mind_of(ents_.slot[row]);
    if (!m || !is_a(*m, mobs::kClassRaider) || dead_or_dying(row)) return false;
    return own<RaiderOwn>(*m, mobs::kClassRaider).can_join_raid && m->no_action_time <= Raid::kMaxNoAction;
}

// Raider.isCaptain: "!banner.isEmpty() && ItemStack.matches(banner, getOminousBannerInstance(...)) && isPatrolLeader()"
bool Game::is_captain(u32 row) const {
    const RaiderOwn* o = raider_own(row);
    return o && o->leader && wears_ominous_banner(row);
}

// Raid.getOminousBannerInstance: a white banner with Raid.getBannerComponentPatch's four components. Made once a game, on its
// thread - what a stack carries is a number of its thread's own store (item::Patches) -, so that whether a stack is one is
// two numbers compared.
const ItemStack& Game::ominous_banner() const {
    if (LIKELY(!ominous_banner_.empty())) return ominous_banner_;
    base::ByteBuf bytes;
    nbt::SnbtError why;
    nbt::Doc doc;
    const bool read =
        nbt::read_snbt_fully(
            R"({id:"minecraft:white_banner",count:1,components:{)"
            R"("minecraft:banner_patterns":[{pattern:"minecraft:rhombus",color:"cyan"},)"
            R"({pattern:"minecraft:stripe_bottom",color:"light_gray"},{pattern:"minecraft:stripe_center",color:"gray"},)"
            R"({pattern:"minecraft:border",color:"light_gray"},{pattern:"minecraft:stripe_middle",color:"black"},)"
            R"({pattern:"minecraft:half_horizontal",color:"light_gray"},{pattern:"minecraft:circle",color:"light_gray"},)"
            R"({pattern:"minecraft:border",color:"black"}],)"
            R"("minecraft:tooltip_display":{hidden_components:["minecraft:banner_patterns"]},)"
            R"("minecraft:item_name":{translate:"block.minecraft.ominous_banner"},"minecraft:rarity":"uncommon"}})",
            bytes, why) &&
        doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
        item::stack_from_nbt(doc.root(), ominous_banner_) == item::Verdict::kOk;
    if (!read) {
        LOG_WARN("the ominous banner is no stack: %s", why.arg.c_str());
        ominous_banner_ = ItemStack(gen::item::kWhiteBanner, 1);
    }
    return ominous_banner_;
}

bool Game::is_ominous_banner(const ItemStack& stack) const {
    return stack.item() == gen::item::kWhiteBanner && item::matches(stack, ominous_banner());
}
bool Game::wears_ominous_banner(u32 row) const { return is_ominous_banner(equipment(row, equip::kHead)); }

// "setItemSlot(EquipmentSlot.HEAD, Raid.getOminousBannerInstance(...)); setDropChance(EquipmentSlot.HEAD, 2.0f)": it always
// leaves it, and whole. (By slot: a weapon that is looked at again may be a goal that goes.)
void Game::give_ominous_banner(u32 row) {
    const u32 slot = ents_.slot[row];
    set_mob_item(row, equip::kHead, ominous_banner());
    if ((row = ents_.by_slot(slot)) != kNone) ents_.make_cold(row).drop_chance[equip::kHead] = 2.0f;
}

// ---------------------------------------------------------------------------- what patrols (PatrollingMonster)

// setPatrolLeader, setPatrolTarget, findPatrolTarget: each has it patrol from then on.
void Game::set_patrol_leader(u32 row, bool leads) {
    if (RaiderOwn* o = raider_own(row)) o->leader = leads, o->patrolling = true;
}
void Game::set_patrol_target(u32 row, BlockPos to) {
    if (RaiderOwn* o = raider_own(row)) o->patrol_target = to, o->has_patrol_target = o->patrolling = true;
}
// "blockPosition().offset(-500 + random.nextInt(1000), 0, -500 + random.nextInt(1000))"
void Game::find_patrol_target(u32 row, BlockPos from) {
    const i32 dx = -500 + static_cast<i32>(random_int(1000)), dz = -500 + static_cast<i32>(random_int(1000));
    set_patrol_target(row, {java_add(from.x, dx), from.y, java_add(from.z, dz)});
}

// ---------------------------------------------------------------------------- what is of a raid (Raider)

// Raider.finalizeSpawn, and PatrollingMonster's behind it - both before Mob's: "setCanJoinRaid(!is(EntityTypes.WITCH) ||
// spawnReason != NATURAL)"; then, of one that no patrol, event or structure makes, "level.getRandom().nextFloat() < 0.06f &&
// canBeLeader()". Whoever leads has the banner on its head; one that a patrol makes patrols.
void Game::finalize_raider(u32 row, SpawnReason reason) {
    const u32 slot = ents_.slot[row], type = ents_.type[row];
    RaiderOwn* o = raider_own(row);
    if (LIKELY(!o)) return;
    o->can_join_raid = type != entity_type::kWitch || reason != SpawnReason::kNatural;
    if (reason != SpawnReason::kPatrol && reason != SpawnReason::kEvent && reason != SpawnReason::kStructure &&
        random_float() < 0.06f && raider_row(type)->may_lead)
        o->leader = true;
    if (o->leader) {
        give_ominous_banner(row);
        if ((row = ents_.by_slot(slot)) == kNone || !(o = raider_own(row))) return;
    }
    if (reason == SpawnReason::kPatrol) o->patrolling = true;
}

// Raider.aiStep, before Monster's: one of no raid that may join one looks for one about it once a second of the world's; one that
// is after a player or an iron golem is not idle.
void Game::raider_before(u32 row, ai::Mind& m) {
    const RaiderOwn& o = own<RaiderOwn>(m, mobs::kClassRaider);
    if (!o.can_join_raid) return;
    if (o.raid == 0) {
        if (LIKELY(raids_.empty()) || time_ % 20 != 0 || dead_or_dying(row)) return;
        Raid* near = raid_at({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
        if (near && may_join_raid(row)) join_raid(*near, near->groups_spawned, row);
        return;
    }
    if (m.target == 0 || dead_or_dying(row)) return;
    const u32 target = target_of(row, m);
    if (target == kNone) return;
    const u32 type = ents_.type[target];
    if (type == entity_type::kPlayer || type == entity_type::kIronGolem) m.no_action_time = 0;
}

// Raider.hurtServer, ahead of all the rest of it: the bar shows what its raid had left before this hit.
void Game::raider_hurt(u32 row) {
    if (Raid* r = raid_of(row); r && r->active) raid_bar(*r);
}

// Raider.die, before LivingEntity's: its wave has no leader any more if it was that, who killed it is a hero if a player did,
// and what it had stays in what the wave came with. One whose raid was stopped is taken out of that too, which is an object like
// any other to it ("raid.removeFromRaid(...)": "raider.setCurrentRaid(null)"): it is of no raid as its loot is drawn, and a
// captain leaves its bottle (RaiderPredicate asks "hasRaid() == false").
void Game::raider_dies(u32 row, const entity::DamageSource& source) {
    RaiderOwn* o = raider_own(row);
    if (LIKELY(!o || o->raid == 0)) return;
    Raid* r = raid_by_id(o->raid);
    if (!r) {
        o->raid = 0;
        return;
    }
    if (o->leader) drop_leader(*r, o->wave);
    if (const u32 killer = source.cause == entity::kNoEntity ? kNone : ents_.by_slot(source.cause);
        killer != kNone && killer < players_.size()) {
        const Uuid& id = ents_.uuid[killer];
        if (std::find(r->heroes.begin(), r->heroes.end(), id) == r->heroes.end()) r->heroes.push_back(id);
    }
    leave_raid(*r, ents_.handle(row), o->wave, health(row), false);
}

// It goes - its chunk is written, it is in another dimension, it is discarded: what its raid still counts it as until it next
// looks (Raid::Member).
void Game::raider_gone(u32 row) {
    const RaiderOwn* o = raider_own(row);
    Raid* r = o ? raid_by_id(o->raid) : nullptr;
    if (!r) return;
    const entity::Handle self = ents_.handle(row);
    for (Raid::Member& m : r->members)
        if (m.who == self) m.health = health(row), m.leader = o->leader;
}

// Raider.pickUpItem, of an item that is the banner of a raid whose wave has no leader ("getLeader(getWave()) == null": one that
// is dead and still in the list is one): what is on its head falls by its chance, the banner is on it, and it leads. False: it is
// not that, and is picked up as anything is.
bool Game::raider_takes_banner(u32 slot, u32 item_slot) {
    u32 row = ents_.by_slot(slot), lies = ents_.by_slot(item_slot);
    if (row == kNone || lies == kNone) return false;
    RaiderOwn* o = raider_own(row);
    if (!o || !is_ominous_banner(ents_.item[lies])) return false;
    Raid* r = raid_by_id(o->raid);
    if (!r || !r->active || r->leader_of(o->wave) != 0) return false;
    if (const ItemStack worn = equipment(row, equip::kHead); !worn.empty()) {
        const entity::Cold* c = ents_.cold(row);
        const double chance = static_cast<double>(c ? c->drop_chance[equip::kHead] : entity::kDefaultDropChance);
        if (static_cast<double>(std::max(random_float() - 0.1f, 0.0f)) < chance)
            spawn_item(worn, ents_.x[row], ents_.y[row], ents_.z[row], 10);  // spawnAtLocation
        if ((row = ents_.by_slot(slot)) == kNone) return true;
    }
    lies = ents_.by_slot(item_slot);
    const ItemStack banner = ents_.item[lies];
    item_picked_up(row, item_slot);
    equip_in_world(row, equip::kHead, banner);
    row = ents_.by_slot(slot), lies = ents_.by_slot(item_slot);
    // "take(entity, itemStack.getCount()); entity.discard()"
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::TakeItemEntity{ents_.net_id(lies), ents_.net_id(row), banner.count()});
    tracker_.broadcast(lies, {scratch_.data, scratch_.len}, out_.data());
    remove_item(item_slot);
    if ((row = ents_.by_slot(slot)) == kNone || !(o = raider_own(row))) return true;
    set_leader(*r, o->wave, row);
    set_patrol_leader(ents_.by_slot(slot), true);
    return true;
}

// ...and of whatever its goal went for (ObtainRaidLeaderBannerGoal), or it stands on: the banner, or as any mob does.
void Game::raider_picks_up(u32 slot, u32 item_slot) {
    if (!raider_takes_banner(slot, item_slot)) mob_picks_up(slot, item_slot, pickup_bases(slot));
}

// setCelebrating: IS_CELEBRATING, by which its client holds up its arms (AbstractIllager.getArmPose).
void Game::set_celebrating(u32 row, bool on) {
    if (raider_own(row)) ents_.set_shown(row, gen::entity_data::raider::kIsCelebrating, on);
}

// ---------------------------------------------------------------------------- who is of a raid (Raid)

// addWaveMob: a raider that is known by its UUID in that wave - it was unloaded, and is back - is the same one.
void Game::enter_wave(Raid& r, i32 wave, u32 row, bool count_health) {
    const Uuid& id = ents_.uuid[row];
    const auto at =
        std::find_if(r.members.begin(), r.members.end(), [&](const Raid::Member& m) { return m.wave == wave && m.id == id; });
    const Raid::Member now{ents_.handle(row), id, wave, health(row), false};
    if (at != r.members.end())
        *at = now;
    else
        r.members.push_back(now);
    if (count_health) r.total_health += health(row);
    raid_bar(r);
    raids_changed_ = true;
}

// joinRaid(level, groupNumber, raider, pos, exists), of one that is in the world. (setCurrentRaid, setWave, setCanJoinRaid(true),
// setTicksOutsideRaid(0).)
void Game::join_raid(Raid& r, i32 wave, u32 row) {
    RaiderOwn* o = raider_own(row);
    if (!o) return;
    enter_wave(r, wave, row, true);
    o->raid = r.id, o->wave = wave, o->can_join_raid = true, o->ticks_outside = 0;
}

// removeFromRaid(level, raider, removeFromTotalHealth): out of the wave it says it is of - and, if it was in that, of no raid.
void Game::leave_raid(Raid& r, entity::Handle who, i32 wave, float its_health, bool forget_health) {
    const auto at =
        std::find_if(r.members.begin(), r.members.end(), [&](const Raid::Member& m) { return m.who == who && m.wave == wave; });
    if (at == r.members.end()) return;
    r.members.erase(at);
    if (forget_health) r.total_health -= its_health;
    if (const u32 row = ents_.resolve(who); row != kNone)
        if (RaiderOwn* o = raider_own(row)) o->raid = 0;
    raid_bar(r);
    raids_changed_ = true;
}

void Game::set_leader(Raid& r, i32 wave, u32 row) {
    drop_leader(r, wave);
    r.leaders.push_back({wave, ents_.handle(row)});
    give_ominous_banner(row);
}
void Game::drop_leader(Raid& r, i32 wave) {  // removeLeader
    std::erase_if(r.leaders, [&](const Raid::Leader& l) { return l.wave == wave; });
}

// updateBossbar: what they all have over what the wave came with. (Nobody over nothing is no number, which the bar is told all
// the same: ServerBossEvent.setProgress takes any that is not the one it has.)
void Game::raid_bar(Raid& r) {
    float left = 0.0f;
    for (Raid::Member& m : r.members) {
        if (const u32 row = ents_.resolve(m.who); row != kNone) m.health = health(row);
        left += m.health;
    }
    bar_progress(r.bar, clamp_unit(left / r.total_health));
}

// applyRaidBuffs(level, wave, spawn), of whichever class: a vindicator is given an iron axe and a pillager keeps its crossbow,
// and either is enchanted by the odds of the raid's omen - the more, the later the wave (the providers of
// VanillaEnchantmentProviders are one enchantment each: raid/vindicator, .._post_wave_5; raid/pillager_post_wave_3, .._5). The
// others' are empty.
void Game::apply_raid_buffs(u32 slot, const Raid& r, i32 wave) {
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return;
    const u32 type = ents_.type[row];
    if (type != entity_type::kVindicator && type != entity_type::kPillager) return;
    const bool enchanted = random_float() <= raid_enchant_odds(r.omen_level);
    const i32 normal = raids::kGroups[2], easy = raids::kGroups[1];
    const float special = special_multiplier({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
    if (type == entity_type::kVindicator) {
        ItemStack axe(gen::item::kIronAxe, 1);
        if (enchanted) enchant_by(wave > normal ? packs::kVindicatorPostWave5 : packs::kVindicator, axe, special);
        set_mob_item(row, equip::kMainhand, std::move(axe));
        return;
    }
    if (!enchanted || wave <= easy) return;
    ItemStack crossbow(gen::item::kCrossbow, 1);
    enchant_by(wave > normal ? packs::kPillagerPostWave5 : packs::kPillagerPostWave3, crossbow, special);
    set_mob_item(row, equip::kMainhand, std::move(crossbow));
}

// ---------------------------------------------------------------------------- a raid that begins

// Raid's constructor: "new ServerBossEvent(Mth.createInsecureUUID(random), RAID_NAME_COMPONENT, RED, NOTCHED_10)".
Raid& Game::add_raid(const KeptRaid& kept) {
    raids_.push_back(std::make_unique<Raid>());
    Raid& r = *raids_.back();
    static_cast<KeptRaid&>(r) = kept;
    r.bar.id = {(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    r.bar.name = raid_name();
    r.bar.color = bar_color::kRed, r.bar.overlay = bar_overlay::kNotched10;
    return r;
}

// Raids.createOrExtendRaid(player, raidPosition): the raid about the village's points of interest that are held - about the place
// itself where none is -, a new one if none is there; and the player's omen is taken up by one that has not begun, or has room
// for more. Null: a spectator's, or no raid may be here.
Raid* Game::create_or_extend_raid(u32 pi, BlockPos at) {
    if (players_[pi].spectator() || !raids_on_) return nullptr;
    // "level.environmentAttributes().getValue(EnvironmentAttributes.CAN_START_RAID, raidPosition)"
    if (UNLIKELY(places_ != nullptr) ? !says(of_place::kGameplayCanStartRaid, at) : !raids::kCanStart[dim_.type]) return nullptr;
    const BlockPos centre = village_middle(at);
    Raid* r = raid_at(centre);
    if (!r) {
        KeptRaid made;
        made.id = ++next_raid_id_;  // getUniqueId: "return ++nextId" - the first is two
        made.center = centre;
        made.groups = raids::kGroups[static_cast<u32>(difficulty_)];
        r = &add_raid(made);
        r->bar.progress = 0.0f;
    }
    if (!r->started || r->omen_level < Raid::kMaxOmenLevel) absorb_raid_omen(*r, pi);
    raids_changed_ = true;
    return r;
}

// absorbRaidOmen: "raidOmenLevel += effect.getAmplifier() + 1; raidOmenLevel = Mth.clamp(raidOmenLevel, 0, 5); if
// (!hasFirstWaveSpawned()) { player.awardStat(Stats.RAID_TRIGGER); RAID_OMEN.trigger(player); }".
void Game::absorb_raid_omen(Raid& r, u32 pi) {
    const entity::Active* omen = ents_.effects.find(ents_.slot[pi], fx::kRaidOmen);
    if (!omen) return;
    r.omen_level = std::clamp(r.omen_level + static_cast<i32>(omen->now.amplifier) + 1, 0, Raid::kMaxOmenLevel);
    if (r.first_wave_spawned()) return;
    award_stat(pi, stat::gen::kRaidTrigger);
    Criteria::voluntary_exile(*this, pi);
}

// stop: it is over for good, and whoever saw its bar sees it no more. (Raids.tick takes it out of the list.)
void Game::stop_raid(Raid& r) {
    r.active = false;
    bar_remove_all(r.bar);
    r.status = RaidStatus::kStopped;
}

// ---------------------------------------------------------------------------- villages (docs/conventions/villages.md)

// Raids.createOrExtendRaid's middle of a village: what is held of #village within 64 blocks of the place - beds, workplaces,
// bells -, all of it added up and shared out. Where nothing is held it is the place itself.
BlockPos Game::village_middle(BlockPos at) const {
    double x = 0.0, y = 0.0, z = 0.0;
    i32 count = 0;
    poi_.in_range(world::poi::village_types(), at, 64, world::poi::Occupancy::kOccupied, [&](const world::poi::Record& p) {
        x += static_cast<double>(p.pos.x), y += static_cast<double>(p.pos.y), z += static_cast<double>(p.pos.z);
        ++count;
        return false;
    });
    if (count == 0) return at;
    const double share = 1.0 / static_cast<double>(count);
    return {floor_int(x * share), floor_int(y * share), floor_int(z * share)};
}

// moveRaidCenterToNearbyVillageSection: "SectionPos.cube(SectionPos.of(center), 2).filter(level::isVillage)
// .map(SectionPos::center).min(...)" - the nearest middle of a section within two of its own that is in a village; of two that
// are as near the first, as the cube is walked (x, then y, then z). None: it stays.
void Game::move_raid_centre(Raid& r) {
    namespace poi = world::poi;
    const poi::SectionPos own = poi::section_of(r.center);
    BlockPos to = r.center;
    double best = std::numeric_limits<double>::infinity();
    for (i32 z = -2; z <= 2; ++z)
        for (i32 y = -2; y <= 2; ++y)
            for (i32 x = -2; x <= 2; ++x) {
                const poi::SectionPos s{own.x + x, own.y + y, own.z + z};
                if (poi_.sections_to_village(s) > 1) continue;  // ServerLevel.isVillage(SectionPos)
                const BlockPos middle = poi::center_of(s);
                if (const double far = r.distance_sqr(middle); far < best) best = far, to = middle;
            }
    r.center = to;
}

// ---------------------------------------------------------------------------- a tick of them all

// Raids.tick, ServerLevel.tick's between the scheduled ticks of its fluids and its chunks'.
void Game::tick_raids() {
    raids_tick_ = java_add(raids_tick_, 1);
    if (LIKELY(raids_.empty())) return;
    for (usize i = 0; i < raids_.size();) {
        Raid& r = *raids_[i];
        if (!raids_on_) stop_raid(r);
        if (r.stopped()) {
            raids_.erase(raids_.begin() + static_cast<isize>(i));
            raids_changed_ = true;
            continue;
        }
        tick_raid(r);
        ++i;
    }
}

// Raid.tick
void Game::tick_raid(Raid& r) {
    if (r.status == RaidStatus::kOngoing) {
        const bool was_active = r.active;
        // "level.hasChunkAt(center)": while somebody has it. A raid that everybody has left waits for them: its chunk stays for a
        // while, but no wave would find a place there.
        r.active = somebody_has(r.center.x >> 4, r.center.z >> 4);
        if (difficulty_ == Difficulty::kPeaceful) return stop_raid(r);
        if (was_active != r.active) bar_visible(r.bar, r.active);
        if (!r.active) return;
        if (!is_village(r.center)) {
            move_raid_centre(r);
            if (!is_village(r.center)) {
                // (Either way this tick goes on: a raid that was stopped just now may still have its horn blown.)
                if (r.first_wave_spawned())
                    r.status = RaidStatus::kLoss;
                else
                    stop_raid(r);
            }
        }
        if (++r.ticks_active >= Raid::kTimeout) return stop_raid(r);
        const i32 alive = r.alive();
        if (alive == 0 && r.has_more_waves()) {
            if (r.cooldown > 0) {
                bool look = !r.has_wave_pos && r.cooldown % 5 == 0;
                if (r.has_wave_pos && !ticks_entities_at(r.wave_pos)) look = true;
                if (look) r.has_wave_pos = find_wave_pos(r, 8, r.wave_pos);  // getValidSpawnPos
                if (r.cooldown == Raid::kPreRaidTicks || r.cooldown % 20 == 0) raid_players(r);
                --r.cooldown;
                bar_progress(r.bar, clamp_unit(static_cast<float>(Raid::kPreRaidTicks - r.cooldown) / 300.0f));
            } else if (r.cooldown == 0 && r.first_wave_spawned()) {
                r.cooldown = Raid::kPreRaidTicks;
                bar_name(r.bar, raid_name());
                return;
            }
        }
        if (r.ticks_active % 20 == 0) {
            raid_players(r);
            raid_members(r);
            bar_name(r.bar, raid_name(alive <= Raid::kLowMobs ? alive : 0));
        }
        bool horn = false;
        i32 failed = 0;
        while (r.should_spawn_group()) {
            BlockPos at = r.wave_pos;
            if (r.has_wave_pos || find_wave_pos(r, 20, at)) {
                r.started = true;
                spawn_wave(r, at);
                if (!horn) blow_raid_horn(r, at);
                horn = true;
            } else {
                ++failed;
            }
            if (failed > 5) {
                stop_raid(r);
                break;
            }
        }
        if (r.started && !r.has_more_waves() && alive == 0) {
            if (r.post_raid_ticks < Raid::kPostRaidTicks)
                ++r.post_raid_ticks;
            else
                win_raid(r);
        }
        raids_changed_ = true;
    } else if (r.over()) {
        if (++r.celebration_ticks >= Raid::kCelebrationTicks) return stop_raid(r);
        if (r.celebration_ticks % 20 != 0) return;
        raid_players(r);
        bar_visible(r.bar, true);
        if (r.victory()) {
            bar_progress(r.bar, 0.0f);
            bar_name(r.bar, encoded(text::Text::translatable("event.minecraft.raid.victory.full")));
        } else {
            bar_name(r.bar, encoded(text::Text::translatable("event.minecraft.raid.defeat.full")));
        }
    }
}

// Raid.tick, forty ticks from the last blow: "status = VICTORY", and every hero that is in this dimension, lives and is no
// spectator has the effect for as long as it lasts - and, if it is a player, has won a raid.
void Game::win_raid(Raid& r) {
    r.status = RaidStatus::kVictory;
    for (const Uuid& id : r.heroes) {
        const u32 row = entity_with(id);  // "level.getEntity(heroUUID)"
        if (row == kNone || !living(row) || (row < players_.size() && players_[row].spectator())) continue;
        // "new MobEffectInstance(MobEffects.HERO_OF_THE_VILLAGE, 48000, raidOmenLevel - 1, false, false, true)": of no omen its
        // amplifier is clamped to nought
        entity::Effect hero{Raid::kHeroTicks, static_cast<u8>(fx::kHeroOfTheVillage),
                            static_cast<u8>(std::max(r.omen_level - 1, 0))};
        hero.flags = entity::Effect::kShowIcon;
        add_effect(row, hero);
        if (row >= players_.size()) continue;
        award_stat(row, stat::gen::kRaidWin);
        Criteria::hero_of_the_village(*this, row);
    }
}

// isPositionEntityTicking
bool Game::ticks_entities_at(BlockPos pos) const {
    const world::Chunk* c = world_.find(pos.x >> 4, pos.z >> 4);
    return c && c->ticking && c->sim_refs;
}

// hasChunksAt(x - 10, z - 10, x + 10, z + 10)
bool Game::chunks_about(i32 x, i32 z, i32 reach) const {
    for (i32 cz = (z - reach) >> 4; cz <= (z + reach) >> 4; ++cz)
        for (i32 cx = (x - reach) >> 4; cx <= (x + reach) >> 4; ++cx)
            if (!world_.find(cx, cz)) return false;
    return true;
}

// findRandomSpawnPos(level, maxTries): on a circle about the centre that draws in as the count runs down - from 98 blocks to
// none -, a place on the ground that is in no village until the last eight seconds, where a ravager could stand or on snow.
bool Game::find_wave_pos(const Raid& r, i32 tries, BlockPos& out) {
    const i32 seconds = r.cooldown / 20;
    const float far = 0.22f * static_cast<float>(seconds) - 0.24f;
    const i32 step = floor_int(static_cast<double>(far));
    const float start = random_float() * 6.2831855f;
    for (i32 i = 0; i < tries; ++i) {
        const double angle = static_cast<double>(start + 3.1415927f * static_cast<float>(i) / 8.0f);
        BlockPos at;
        at.x = r.center.x + floor_int(static_cast<double>(phys::mth_cos(angle) * 32.0f * far)) +
               static_cast<i32>(random_int(3)) * step;
        at.z = r.center.z + floor_int(static_cast<double>(phys::mth_sin(angle) * 32.0f * far)) +
               static_cast<i32>(random_int(3)) * step;
        // "level.getHeight(WORLD_SURFACE, x, z)": of a chunk that is not here the bottom of the world.
        const world::Chunk* c = world_.find(at.x >> 4, at.z >> 4);
        at.y =
            world_.min_y() +
            (c ? static_cast<i32>(c->world_surface_at((static_cast<u32>(at.x) & 15) | (static_cast<u32>(at.z) & 15) << 4)) : 0);
        if (std::abs(at.y - r.center.y) > 96) continue;
        if (is_village(at) && seconds > 7) continue;
        if (!chunks_about(at.x, at.z, 10) || !ticks_entities_at(at)) continue;
        const bool on_snow = world::block_of(world_.block(at.x, at.y - 1, at.z)) ==
                                 world::block_of(static_cast<world::BlockState>(gen::block::kSnow)) &&
                             world::is_air(world_.block(at.x, at.y, at.z));
        if (!spawn_position_ok(entity_type::kRavager, at) && !on_snow) continue;
        out = at;
        return true;
    }
    return false;
}

// updatePlayers: its bar is shown to whoever lives and has this raid about it (validPlayer: "player.isAlive() &&
// level.getRaidAt(player.blockPosition()) == this").
void Game::raid_players(Raid& r) {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        const bool in = !(ents_.flags[pi] & entity::flag::kGone) && alive(pi) &&
                        raid_at({floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])}) == &r;
        if (in)
            bar_add(r.bar, pi);
        else if (!r.bar.players.empty())
            bar_remove(r.bar, pi);
    }
}

// updateRaiders, once a second: who is gone, too far off, or has been outside the village and near nobody for too long is of the
// raid no more - and with it goes what it had, and its lead.
void Game::raid_members(Raid& r) {
    std::vector<Raid::Member> out;  // (toRemove: the lists are changed once all of them have been looked at)
    for (const Raid::Member& m : r.members) {
        const u32 row = ents_.resolve(m.who);
        RaiderOwn* o = row == kNone ? nullptr : raider_own(row);
        if (!o) {
            out.push_back(m);
            continue;
        }
        const BlockPos at{floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])};
        Raid::Member now{m.who, m.id, o->wave, health(row), o->leader};
        if (!(r.distance_sqr(at) < Raid::kRemovalSqr)) {
            out.push_back(now);
            continue;
        }
        if (tick_count(row) <= 600) continue;
        // ("level.getEntity(raider.getUUID()) == null": of one that is not removed, never)
        if (!is_village(at) && mind_of(ents_.slot[row])->no_action_time > Raid::kMaxNoAction) ++o->ticks_outside;
        if (o->ticks_outside >= Raid::kOutsideTimeout) out.push_back(now);
    }
    for (const Raid::Member& m : out) {
        leave_raid(r, m.who, m.wave, m.health, true);
        if (m.leader) drop_leader(r, m.wave);
    }
}

// playSound: whoever is within 64 blocks, or has the bar, hears the horn from where the wave comes: thirteen blocks from them.
// (A volume of 64 is heard a thousand blocks off; who hears it is decided here.)
void Game::blow_raid_horn(const Raid& r, BlockPos at) {
    const u64 seed = random();
    const double x = static_cast<double>(at.x) + 0.5, z = static_cast<double>(at.z) + 0.5;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (ents_.flags[pi] & entity::flag::kGone) continue;
        const double dx = x - ents_.x[pi], dz = z - ents_.z[pi];
        const double far = std::sqrt(dx * dx + dz * dz);
        if (!(far <= 64.0) && std::find(r.bar.players.begin(), r.bar.players.end(), ents_.handle(pi)) == r.bar.players.end())
            continue;
        send(pi, cb::Sound{gen::sound::kEventRaidHorn, cb::Sound::kSourceNeutral, ents_.x[pi] + 13.0 / far * dx, ents_.y[pi],
                           ents_.z[pi] + 13.0 / far * dz, 64.0f, 1.0f, seed});
    }
}

// ---------------------------------------------------------------------------- a wave

// "type.create(level, EVENT)" - a patrol's, PATROL -, put where it comes and in the world at once: kNone where nobody can be made
// - as in vanilla the wave goes on to its next type then.
u32 Game::make_raider(u32 type, double x, double y, double z) {
    if (!can_spawn(type) || ents_.full()) return kNone;
    // (LivingEntity's constructor: "setYRot(random.nextFloat() * 6.2831855f)" - degrees, and so hardly a turn.)
    return summon(type, x, y, z, random_float() * 6.2831855f);
}

// joinRaid(.., exists = false): it is of the raid before it is finished, for its class asks (a vindicator has no axe of its own).
void Game::send_raider(Raid& r, i32 wave, u32 slot) {
    join_raid(r, wave, ents_.by_slot(slot));
    finalize_spawn(slot, nullptr, SpawnReason::kEvent);
    apply_raid_buffs(slot, r, wave);
    if (ents_.by_slot(slot) != kNone) movers_[slot].body.on_ground = true;
}

// spawnGroup(level, pos)
void Game::spawn_wave(Raid& r, BlockPos at) {
    const i32 wave = r.groups_spawned + 1;
    const bool bonus = r.should_spawn_bonus_group();
    const u32 difficulty = static_cast<u32>(difficulty_);
    // "raider.setPos(pos.getX() + 0.5, pos.getY() + 1.0, pos.getZ() + 0.5)"
    const auto make = [&](u32 type) {
        return make_raider(type, static_cast<double>(at.x) + 0.5, static_cast<double>(at.y) + 1.0,
                           static_cast<double>(at.z) + 0.5);
    };
    bool led = false;
    r.total_health = 0.0f;
    for (u32 kind = 0; kind < std::size(raids::kWaveRows); ++kind) {
        const u32 type = raids::kWaveRows[kind].type;
        const i32 n = raid_default_spawns(kind, wave, r.groups, bonus) +
                      raid_bonus_spawns(kind, wave, difficulty, bonus, [this](u32 bound) { return random_int(bound); });
        i32 ravagers = 0;
        for (i32 i = 0; i < n; ++i) {
            const u32 slot = make(type);
            if (slot == kNone) break;
            if (!led && raider_row(type)->may_lead) {
                set_patrol_leader(ents_.by_slot(slot), true);
                set_leader(r, wave, ents_.by_slot(slot));
                led = true;
            }
            send_raider(r, wave, slot);
            if (type != entity_type::kRavager) continue;
            // Who rides it: of the fifth wave a pillager; from the seventh on the first of a wave carries an evoker, the others a
            // vindicator.
            u32 rider = kNone;
            if (wave == raids::kGroups[2])
                rider = make(entity_type::kPillager);
            else if (wave >= raids::kGroups[3])
                rider = make(ravagers == 0 ? entity_type::kEvoker : entity_type::kVindicator);
            ++ravagers;
            if (rider == kNone) continue;
            send_raider(r, wave, rider);
            // "ridingRaider.snapTo(pos, 0.0f, 0.0f); ridingRaider.startRiding(raider, false, false)" (its head stays as it was
            // made)
            if (const u32 row = ents_.by_slot(rider); row != kNone) {
                ents_.yaw[row] = ents_.pitch[row] = 0.0f;
                tracker_.created_turned(row);
            }
            seat_beside(rider, slot);
        }
    }
    r.has_wave_pos = false;
    ++r.groups_spawned;
    raid_bar(r);
    raids_changed_ = true;
}

// ---------------------------------------------------------------------------- what is kept

namespace {
constexpr u8 kRaidsVersion = 1;
constexpr u8 kStarted = 1, kActive = 2;
constexpr u32 kMostRaids = 1u << 16, kMostHeroes = 1u << 16;  // more is no file of ours
constexpr i32 kMostGiven = 1 << 30;                           // likewise: and as many again may follow (Game::next_raid_id_)
}  // namespace

// u8 version (1), i32 next_id, i32 tick, VarInt n, then n times: i32 id, u8 kStarted.., u8 the status, i64 ticks_active, u8
// omen_level, u8 groups, i32 groups_spawned, i32 cooldown, i32 post_raid_ticks, f32 total_health, three i32 of the centre, VarInt
// m and m UUIDs.
void write_raids(const KeptRaids& k, base::ByteBuf& out) {
    usize room = 9 + kVarIntMaxBytes;
    for (const KeptRaid& r : k.raids) room += 60 + kVarIntMaxBytes + 16 * r.heroes.size();
    u8* p = out.reserve(room);
    p = put_u8(p, kRaidsVersion);
    p = put_be32(put_be32(p, static_cast<u32>(k.next_id)), static_cast<u32>(k.tick));
    p = put_varint(p, static_cast<u32>(k.raids.size()));
    for (const KeptRaid& r : k.raids) {
        p = put_be32(p, static_cast<u32>(r.id));
        p = put_u8(p, static_cast<u8>((r.started ? kStarted : 0) | (r.active ? kActive : 0)));
        p = put_u8(p, static_cast<u8>(r.status));
        p = put_be64(p, static_cast<u64>(r.ticks_active));
        p = put_u8(put_u8(p, static_cast<u8>(r.omen_level)), static_cast<u8>(r.groups));
        p = put_be32(put_be32(put_be32(p, static_cast<u32>(r.groups_spawned)), static_cast<u32>(r.cooldown)),
                     static_cast<u32>(r.post_raid_ticks));
        p = put_f32(p, r.total_health);
        p = put_be32(put_be32(put_be32(p, static_cast<u32>(r.center.x)), static_cast<u32>(r.center.y)),
                     static_cast<u32>(r.center.z));
        p = put_varint(p, static_cast<u32>(r.heroes.size()));
        for (const Uuid& id : r.heroes) p = proto::put_uuid(p, id);
    }
    out.commit(p);
}

bool read_raids(std::span<const u8> bytes, i32 min_y, i32 max_y, KeptRaids& k) {
    constexpr i64 kReach = 30'000'000;
    Reader in(bytes.data(), bytes.size());
    if (in.u8v() != kRaidsVersion) return false;
    k.next_id = static_cast<i32>(in.be32()), k.tick = static_cast<i32>(in.be32());
    const u32 n = in.varint();
    if (!in.ok || n > kMostRaids || k.next_id < 1 || k.next_id > kMostGiven) return false;
    k.raids.clear();
    for (u32 i = 0; i < n && in.ok; ++i) {
        KeptRaid r;
        r.id = static_cast<i32>(in.be32());
        const u8 flags = in.u8v(), status = in.u8v();
        r.started = (flags & kStarted) != 0, r.active = (flags & kActive) != 0;
        r.status = static_cast<RaidStatus>(status);
        r.ticks_active = static_cast<i64>(in.be64());
        r.omen_level = in.u8v(), r.groups = in.u8v();
        r.groups_spawned = static_cast<i32>(in.be32()), r.cooldown = static_cast<i32>(in.be32());
        r.post_raid_ticks = static_cast<i32>(in.be32());
        r.total_health = in.f32();
        r.center.x = static_cast<i32>(in.be32()), r.center.y = static_cast<i32>(in.be32()),
        r.center.z = static_cast<i32>(in.be32());
        const u32 heroes = in.varint();
        if (!in.ok || heroes > kMostHeroes) return false;
        for (u32 h = 0; h < heroes && in.ok; ++h) r.heroes.push_back(in.uuid());
        // (No raid is ever at any of these, whatever the bytes say.)
        if (r.id < 2 || r.id > k.next_id || status > static_cast<u8>(RaidStatus::kStopped) || r.ticks_active < 0 ||
            r.ticks_active > Raid::kTimeout || r.omen_level > Raid::kMaxOmenLevel ||
            r.groups >= static_cast<i32>(raids::kWaves) || r.groups_spawned < 0 || r.groups_spawned > r.groups + 1 ||
            r.cooldown < 0 || r.cooldown > Raid::kPreRaidTicks || r.post_raid_ticks < 0 ||
            r.post_raid_ticks > Raid::kPostRaidTicks || !std::isfinite(r.total_health) || std::abs(i64{r.center.x}) > kReach ||
            std::abs(i64{r.center.z}) > kReach || r.center.y < min_y - 512 || r.center.y > max_y + 512)
            return false;
        for (const KeptRaid& other : k.raids)
            if (other.id == r.id) return false;
        k.raids.push_back(std::move(r));
    }
    return in.ok;
}

// raids.bin, read as the world opens, on this thread, before any chunk with a raider in it is.
void Game::load_raids() {
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    std::FILE* file = std::fopen((dir + "/raids.bin").c_str(), "rb");
    if (!file) return;
    std::vector<u8> bytes;
    u8 part[4096];
    for (usize n; (n = std::fread(part, 1, sizeof part, file)) > 0 && bytes.size() < Files::kMaxSize;)
        bytes.insert(bytes.end(), part, part + n);
    std::fclose(file);
    KeptRaids kept;
    // (Where any world can lie, for this one may have been another height when the raid began: DimensionType.MIN_Y, MAX_Y.)
    if (!read_raids(bytes, -2032, 2031, kept)) {
        LOG_ERROR("%s/raids.bin is not a file this server reads: the raids that went on are forgotten", dir.c_str());
        return;
    }
    next_raid_id_ = kept.next_id, raids_tick_ = kept.tick;
    for (const KeptRaid& r : kept.raids) add_raid(r);
}

void Game::save_raids() {
    if (!raids_changed_) return;
    raids_changed_ = false;
    const std::string dir = info_.chunk_dir(dimension_);
    if (dir.empty()) return;
    KeptRaids kept{next_raid_id_, raids_tick_, {}};
    for (const std::unique_ptr<Raid>& r : raids_) kept.raids.push_back(*r);
    base::ByteBuf out;
    write_raids(kept, out);
    files_.write(dir + "/raids.bin", {out.data, out.len});
}

}  // namespace server
