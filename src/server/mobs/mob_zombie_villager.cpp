// SPDX-License-Identifier: GPL-3.0-or-later
// A villager that a zombie kills gets up as a zombie villager, and a zombie villager that is weak and is given a golden apple is
// a villager again some minutes later. Neither thinks here: both are bodies, and all of this is what a body can do. Ports of
// (26.3):
//   Zombie (killedEntity, convertVillagerToZombieVillager - so a husk's, a drowned's, a zombified piglin's and a zombie
//   villager's), ZombieVillager (mobInteract, startConverting, tick, getConversionProgress, finishConversion; add /
//   readAdditionalSaveData: ConversionTime, ConversionPlayer, and Zombie's IsBaby), Villager.setLastHurtByMob, and
//   onReputationEventFrom, of ZOMBIE_VILLAGER_CURED and VILLAGER_HURT
//   VillagerDataHolder (finalizeVillagerType: of which kind either is, by its biome - VillagerType.byBiome), ZombieVillager.
//   initializeZombieVillagerData; Zombie.finalizeSpawn and Drowned.finalizeSpawn, of a zombie that has no mind here
// How the one becomes the other is Mob.convertTo's, whatever the mob (Game::convert_mob, server/mobs/mob_animals.cpp).
//
// The other killedEntity there are: Entity's ("return true"), Creeper's (Game::killed_entity, server/mobs/mob_monsters.cpp) and
// Player's, which counts a statistic - there are none here.
//
// What is NOT here, as villagers do not trade yet: the offers that are drawn for a villager when it is first asked for them
// (getOffers: convertVillagerToZombieVillager asks) - those it has it hands on. Nor the advancement of whoever cured one
// (CURED_ZOMBIE_VILLAGER), nor what a curse binds to a zombie villager, which goes into the villager's inventory in vanilla,
// where nobody sees it again.
#include <algorithm>

#include "entity/variants.hpp"
#include "server/game.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace fx = proto::gen::effect;
namespace mobs = proto::gen::mobs;

namespace {

constexpr u32 kZombieInfected = 1026, kZombieConverted = 1027;  // LevelEvent.SOUND_ZOMBIE_INFECTED, SOUND_ZOMBIE_CONVERTED
constexpr u8 kConverting = 16;                                  // EntityEvent.ZOMBIE_CONVERTING: a client hears it be cured
constexpr u8 kVillagerAngry = 13;                               // EntityEvent.VILLAGER_ANGRY

BlockPos block_position(const entity::Store& ents, u32 row) {
    return {floor_int(ents.x[row]), floor_int(ents.y[row]), floor_int(ents.z[row])};
}

bool silent(const entity::Store& ents, u32 row) {
    const entity::Cold* c = ents.cold(row);
    return c && (c->bits & cold::kSilent);
}

// VillagerProfession.getTrades of what is no trade - and nothing was said of its offers: getOffers makes it an empty list.
bool trades_nothing(const entity::Cold& was) {
    if (was.villager_profession != gen::villager_profession::kNone &&
        was.villager_profession != gen::villager_profession::kNitwit)
        return false;
    nbt::Doc doc;
    return was.unread.empty() || doc.parse(was.unread, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
           !doc.root().get("Offers");
}

// Whether what a body keeps unread (entity::Cold::unread) says yes to a key.
bool keeps_yes(const entity::Cold& c, std::string_view key) {
    nbt::Doc doc;
    return !c.unread.empty() && doc.parse(c.unread, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone &&
           bool_or(doc.root(), key, false);
}

// ...and that from now on it says this, beside whatever else it does.
void keep_flag(entity::Cold& c, std::string_view key, bool value) {
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    nbt::Doc doc;
    if (!c.unread.empty() && doc.parse(c.unread, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone)
        for (const nbt::Tag e : doc.root().entries())
            if (e.name() != key) w.put_raw(e.name(), e.type, e.bytes());
    w.put_byte(key, value);
    w.end_compound();
    c.unread.assign(kept.data, kept.data + kept.len);
}

// What the one hands the other of what both save under the same names and nothing here reads - its trades, what it has heard of
// whom, its experience - as entity::Cold::unread keeps it. `cured_by`: the player it owes its life to.
void hand_over(const entity::Cold& was, const Uuid* cured_by, nbt::Writer& w) {
    nbt::Doc doc;
    nbt::Tag own;
    if (!was.unread.empty() && doc.parse(was.unread, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) own = doc.root();
    if (const nbt::Tag offers = own.get("Offers")) w.put_raw("Offers", offers.type, offers.bytes());
    const nbt::Tag xp = own.get("Xp");
    w.put_int("Xp", xp.numeric() ? xp.int_value() : 0);
    // GossipContainer.CODEC: a list of {Target, Type, Value}. Being cured is worth as much as a villager thinks of anybody:
    // "gossips.add(id, MAJOR_POSITIVE, 20); gossips.add(id, MINOR_POSITIVE, 25)" - the most there is of either (GossipType.max),
    // whatever it had heard before.
    static constexpr struct {
        std::string_view type;
        i32 value;
    } kThanks[2] = {{"major_positive", 20}, {"minor_positive", 25}};
    const nbt::Tag heard = own.get("Gossips");
    const auto stays = [&](nbt::Tag gossip) {
        if (gossip.type != nbt::kCompound) return false;
        const nbt::Tag type = gossip.get("Type");
        Uuid whom;
        return !(cured_by && uuid_of(gossip.get("Target"), whom) && whom == *cured_by && type.type == nbt::kString &&
                 (type.str() == kThanks[0].type || type.str() == kThanks[1].type));
    };
    u32 count = cured_by ? 2 : 0;
    if (heard.type == nbt::kList)
        for (const nbt::Tag gossip : heard.elements()) count += stays(gossip);
    w.begin_list("Gossips", count ? nbt::kCompound : nbt::kEnd, count);
    if (count) {
        if (heard.type == nbt::kList)
            for (const nbt::Tag gossip : heard.elements())
                if (stays(gossip)) w.put_raw(gossip.bytes());
        for (const auto& thanks : kThanks) {
            if (!cured_by) break;
            put_uuid(w, "Target", *cured_by);
            w.put_string("Type", thanks.type);
            w.put_int("Value", thanks.value);
            w.end_compound();
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------- a villager that a zombie kills

// Zombie.killedEntity, of who is about to die: where the game is hard a villager becomes a zombie villager, where it is normal
// one of two ("if (level.getDifficulty() != HARD && random.nextBoolean()) return perished"). False: it has - the villager is
// gone, and nothing of its death is left to happen.
bool Game::zombie_killed(u32 zombie, u32 row) {
    if (ents_.type[row] != entity_type::kVillager) return true;
    if (difficulty_ != Difficulty::kNormal && difficulty_ != Difficulty::kHard) return true;
    if (difficulty_ != Difficulty::kHard && random_int(2) != 0) return true;
    // convertVillagerToZombieVillager: "villager.convertTo(EntityTypes.ZOMBIE_VILLAGER, ConversionParams.single(villager, true,
    // true), zombieVillager -> {...})"
    const BlockPos at = block_position(ents_, zombie);
    const bool quiet = silent(ents_, zombie);
    const entity::Cold was = ents_.cold(row) ? *ents_.cold(row) : entity::Cold{};
    const u32 slot = convert_mob(row, entity_type::kZombieVillager, true);
    if (slot == kNone) return true;
    // "zombieVillager.finalizeSpawn(level, level.getCurrentDifficultyAt(zombieVillager.blockPosition()), CONVERSION, new
    // ZombieGroupData(false, true))": Mob's - which hand it uses is drawn anew -; then Zombie's, of one that another became: no
    // draw for whether it picks things up or is a baby, whether it breaks doors, a pumpkin, its attributes.
    ents_.make_cold(ents_.by_slot(slot)).bits &= static_cast<u16>(~cold::kLeftHanded);
    SpawnGroup group;
    group.kind = SpawnGroup::kZombie;
    finalize_spawn(slot, &group, SpawnReason::kConversion);
    // "setVillagerData(villager.getVillagerData())", behind that: it is what it was, whatever its biome would have it be.
    const u32 made = ents_.by_slot(slot);
    entity::Cold& c = ents_.make_cold(made);
    c.be_villager(entity_type::kZombieVillager, was.villager_type, was.villager_profession, was.villager_level);
    const bool breaks_doors = keeps_yes(c, "CanBreakDoors");
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    hand_over(was, nullptr, w);
    // ("setTradeOffers(villager.getOffers().copy())": who has no trade has no offers, and that is what it is asked for. No offers
    // are {}: "optionalFieldOf("Recipes", List.of())".)
    if (trades_nothing(was)) {
        w.begin_compound("Offers");
        w.end_compound();
    }
    if (breaks_doors) w.put_byte("CanBreakDoors", 1);
    w.end_compound();
    c.unread.assign(kept.data, kept.data + kept.len);
    ents_.dirty[made] |= 1u << ed::zombie_villager::kVillagerData;
    if (!quiet) level_event(kZombieInfected, at, 0);
    return false;
}

// ---------------------------------------------------------------------------- ...and the way back

// ZombieVillager.mobInteract: a golden apple - one that is weak takes it, and is a villager in three to five minutes; one that is
// not does nothing with it, and the player does not eat it either.
Game::Used Game::zombie_villager_interact(u32 pi, u32 row, u32 hand) {
    const Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (held.empty() || held.item() != gen::item::kGoldenApple) return Used::kPass;
    if (!ents_.effects.has(ents_.slot[row], fx::kWeakness)) return Used::kConsume;
    consume(pi, hand);
    start_curing(row, &ents_.uuid[pi], static_cast<i32>(random_int(2401)) + 3600);
    return Used::kSuccessServer;
}

// ZombieVillager.startConverting: it shakes from here on, is weak no more and strong for as long as it takes
// ("Math.min(level().getDifficulty().getId() - 1, 0)": never more than that), and is heard.
void Game::start_curing(u32 row, const Uuid* starter, i32 time) {
    const entity::Handle who = ents_.handle(row);
    auto it = std::find_if(curing_.begin(), curing_.end(), [&](const Curing& c) { return c.who == who; });
    if (it == curing_.end()) it = curing_.insert(curing_.end(), Curing{who, 0, false, {}});
    it->left = time;
    it->has_starter = starter != nullptr;
    it->starter = starter ? *starter : Uuid{};
    ents_.set_monster(row, cold::kConverting, true, ed::zombie_villager::kConverting);
    remove_effect(row, fx::kWeakness);
    if (time > 0)
        add_effect(row, entity::Effect{time, static_cast<u8>(fx::kStrength), 0});  // (one of no ticks is over as it comes)
    entity_event(row, kConverting);
}

// ZombieVillager.getConversionProgress: a tick is worth one - and one tick in a hundred as many more as iron bars and beds are
// about it, each by a draw, of no more than fourteen.
i32 Game::cure_progress(u32 row) {
    i32 amount = 1;
    if (!(random_float() < 0.01f)) return amount;
    const i32 x0 = java_int(ents_.x[row]) - 4, y0 = java_int(ents_.y[row]) - 4, z0 = java_int(ents_.z[row]) - 4;
    u32 found = 0;
    for (i32 x = x0; x < x0 + 8 && found < 14; ++x)
        for (i32 y = y0; y < y0 + 8 && found < 14; ++y)
            for (i32 z = z0; z < z0 + 8 && found < 14; ++z) {
                const u32 block = world::block_of(world_.block(x, y, z));
                if (!std::binary_search(std::begin(mobs::kCuresZombieVillager), std::end(mobs::kCuresZombieVillager), block))
                    continue;
                if (random_float() < 0.3f) ++amount;
                ++found;
            }
    return amount;
}

// ZombieVillager.tick, before the rest of its tick, of the few there are that are on the way back: where it ticks, and while it
// lives.
void Game::tick_curing() {
    usize kept = 0;
    for (usize i = 0; i < curing_.size(); ++i) {
        Curing c = curing_[i];
        const u32 row = ents_.resolve(c.who);
        if (row == kNone) continue;  // (gone - with its chunk, whose bytes say how long it has left, or for good)
        const world::Chunk* chunk = world_.find(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]));
        if (chunk && chunk->ticking && !dead_or_dying(row)) {
            c.left = java_sub(c.left, cure_progress(row));
            if (c.left <= 0 && finish_curing(row, c)) continue;
        }
        curing_[kept++] = c;
    }
    curing_.resize(kept);
}

// ZombieVillager.finishConversion: "convertTo(EntityTypes.VILLAGER, ConversionParams.single(this, false, false), villager ->
// {...})". False: none could be made, and it tries again with its next tick.
bool Game::finish_curing(u32 row, const Curing& how) {
    const BlockPos at = block_position(ents_, row);
    const bool quiet = silent(ents_, row);
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const entity::Cold was = ents_.cold(row) ? *ents_.cold(row) : entity::Cold{};
    const u32 slot = convert_mob(row, entity_type::kVillager, false, false);
    if (slot == kNone) return false;
    // Mob.dropPreservedEquipment(level, stack -> !EnchantmentHelper.has(stack, PREVENT_ARMOR_CHANGE)): what it is sure to leave -
    // what it picked up - lies where it stood. The rest of what it wore is gone.
    for (u32 s = 0; s < item::equip::kCount; ++s)
        if (!was.worn[s].empty() && was.drop_chance[s] > 1.0f && !was.worn[s].enchantment_level(reg::enchantment::kBindingCurse))
            spawn_item(was.worn[s], x, y, z, 10);
    // "level.getPlayerByUUID(conversionStarter)": who cured it, if they are here to be thanked (onReputationEvent).
    const auto here = [&] {
        for (u32 pi = 0; pi < players_.size(); ++pi)
            if (ents_.uuid[pi] == how.starter) return true;
        return false;
    };
    // "villager.setVillagerDataFinalized(getVillagerDataFinalized()); villager.setVillagerData(getVillagerData())": one that was
    // never told what it is, is of its biome's kind in the end (finalizeSpawn, below).
    u32 made = ents_.by_slot(slot);
    entity::Cold& c = ents_.make_cold(made);
    c.be_villager(entity_type::kVillager, was.villager_type, was.villager_profession, was.villager_level);
    c.villager_settled = was.villager_settled;
    if (c.villager_level) ents_.dirty[made] |= 1u << ed::villager::kVillagerData;
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    hand_over(was, how.has_starter && here() ? &how.starter : nullptr, w);
    w.end_compound();
    c.unread.assign(kept.data, kept.data + kept.len);
    // (Villager's constructor: "setCanPickUpLoot(true)" - and preserveCanPickUpLoot is not asked for. Which hand it uses is drawn
    // anew.)
    c.bits = static_cast<u16>((c.bits | cold::kPickUpLoot) & ~cold::kLeftHanded);
    // "villager.finalizeSpawn(level, ..., CONVERSION, null)"
    finalize_spawn(slot, nullptr, SpawnReason::kConversion);
    if ((made = ents_.by_slot(slot)) != kNone) add_effect(made, entity::Effect{200, static_cast<u8>(fx::kNausea), 0});
    if (!quiet) level_event(kZombieConverted, at, 0);
    return true;
}

// ---------------------------------------------------------------------------- what a villager makes of a blow

// Villager.setLastHurtByMob, ahead of LivingEntity's: "serverLevel.onReputationEvent(VILLAGER_HURT, hurtBy, this)" - it thinks
// the worse of whoever that was: "gossips.add(source.getUUID(), GossipType.MINOR_NEGATIVE, 25)", two hundred at the most
// (GossipContainer.add) -, and "if (isAlive() && hurtBy instanceof Player) level.broadcastEntityEvent(this, VILLAGER_ANGRY)", of
// which clouds rise. (What those who see one die of a blow make of it is a mind's: tellWitnessesThatIWasMurdered.)
void Game::villager_hurt(u32 row, u32 by) {
    constexpr std::string_view kType = "minor_negative";
    constexpr i32 kWorse = 25, kWorst = 200;
    const Uuid whom = ents_.uuid[by];
    entity::Cold& c = ents_.make_cold(row);
    nbt::Doc doc;
    nbt::Tag own;
    if (!c.unread.empty() && doc.parse(c.unread, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone) own = doc.root();
    const auto is_it = [&](nbt::Tag gossip) {
        Uuid of;
        const nbt::Tag type = gossip.get("Type");
        return gossip.type == nbt::kCompound && type.type == nbt::kString && type.str() == kType &&
               uuid_of(gossip.get("Target"), of) && of == whom;
    };
    i32 value = 0;
    u32 others = 0;
    const nbt::Tag heard = own.get("Gossips");
    if (heard.type == nbt::kList) {
        for (const nbt::Tag gossip : heard.elements()) {
            if (is_it(gossip))
                value = std::clamp(gossip.get("Value").numeric() ? gossip.get("Value").int_value() : 0, 0, kWorst);
            else
                others += gossip.type == nbt::kCompound;
        }
    }
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    if (own.type == nbt::kCompound)
        for (const nbt::Tag e : own.entries())
            if (e.name() != "Gossips") w.put_raw(e.name(), e.type, e.bytes());
    w.begin_list("Gossips", nbt::kCompound, others + 1);
    if (heard.type == nbt::kList)
        for (const nbt::Tag gossip : heard.elements())
            if (gossip.type == nbt::kCompound && !is_it(gossip)) w.put_raw(gossip.bytes());
    put_uuid(w, "Target", whom);
    w.put_string("Type", kType);
    w.put_int("Value", std::min(value + kWorse, kWorst));
    w.end_compound();
    w.end_compound();
    c.unread.assign(kept.data, kept.data + kept.len);
    if (alive(row) && by < players_.size()) entity_event(row, kVillagerAngry);
}

// Villager.getPlayerReputation: "gossips.getReputation(player.getUUID(), type -> true)" - how much of each kind of gossip it has
// of them, by what that kind weighs (GossipType.weight). What it has heard is in its tag, which is not read for somebody who is
// not in it at all: a golem asks this every other tick, of every villager about it and of whoever is near.
i32 Game::villager_reputation(u32 row, const Uuid& of) const {
    static constexpr struct {
        std::string_view name;
        i32 weight;
    } kKinds[] = {{"major_negative", -5}, {"minor_negative", -1}, {"minor_positive", 1}, {"major_positive", 5}, {"trading", 1}};
    const entity::Cold* c = ents_.cold(row);
    if (!c || c->unread.empty()) return 0;
    char as_said[16];  // (four ints, the high one first and big-endian each)
    store_be64(as_said, of.hi), store_be64(as_said + 8, of.lo);
    const std::string_view all_said(reinterpret_cast<const char*>(c->unread.data()), c->unread.size());
    if (all_said.find(std::string_view(as_said, sizeof as_said)) == std::string_view::npos) return 0;
    nbt::Doc doc;
    if (doc.parse(c->unread, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return 0;
    const nbt::Tag heard = doc.root().get("Gossips");
    if (heard.type != nbt::kList) return 0;
    i32 of_kind[std::size(kKinds)] = {};  // (GossipContainer.update: of one kind said twice of somebody, the last)
    for (const nbt::Tag gossip : heard.elements()) {
        Uuid whom;
        if (gossip.type != nbt::kCompound || !uuid_of(gossip.get("Target"), whom) || whom != of) continue;
        const nbt::Tag type = gossip.get("Type"), value = gossip.get("Value");
        for (u32 k = 0; k < std::size(kKinds) && type.type == nbt::kString; ++k)
            if (type.str() == kKinds[k].name) of_kind[k] = value.numeric() ? value.int_value() : 0;
    }
    u32 all = 0;
    for (u32 k = 0; k < std::size(kKinds); ++k) all += static_cast<u32>(of_kind[k]) * static_cast<u32>(kKinds[k].weight);
    return static_cast<i32>(all);
}

// ---------------------------------------------------------------------------- what one is made as

// ZombieVillager.initializeZombieVillagerData: of any trade there is, by a draw of its own - which nobody is told of: a client
// draws another for the one it makes.
void Game::draw_trade(u32 row) {
    ents_.make_cold(row).villager_profession = static_cast<u8>(random_int(gen::villager_profession::kCount));
}

// VillagerDataHolder.finalizeVillagerType, the first thing in the finalizeSpawn of either: one of which nothing said what it is,
// is of the kind the biome has it stands in.
void Game::finalize_villager_kind(u32 row) {
    if (const entity::Cold* c = ents_.cold(row); c && c->villager_settled) return;
    const BlockPos at = block_position(ents_, row);
    const u32 biome = biome_at(at.x, at.y, at.z);
    settle_villager(row, biome < std::size(mobs::kVillagerOf) ? mobs::kVillagerOf[biome] : entity::kPlainsVillager);
}

// "setVillagerData(getVillagerData().withType(...)); setVillagerDataFinalized(true)" - its biome's, or the one its egg names
// (applyImplicitComponent: VILLAGER_VARIANT). One that is of that kind already is what it was, and nobody is told.
void Game::settle_villager(u32 row, u32 kind) {
    const u32 type = ents_.type[row];
    entity::Cold& c = ents_.make_cold(row);
    c.villager_settled = true;
    if (kind == c.villager_type) return;
    c.be_villager(type, static_cast<u8>(kind), c.villager_profession, c.villager_level);
    ents_.dirty[row] |= 1u << entity::villager_data_of(type);
}

// Zombie.finalizeSpawn behind Mob's, of one that has no mind here, a zombie villager or a drowned: what Game::finalize_monster
// does of one that thinks, draw for draw. `group`, `reason`: as there.
void Game::finalize_zombie_body(u32 slot, SpawnGroup& group, SpawnReason reason) {
    const auto row = [&] { return ents_.by_slot(slot); };
    const float special = special_multiplier(block_position(ents_, row()));
    const bool becomes = reason == SpawnReason::kConversion;
    if (!becomes && random_float() < 0.55f * special) ents_.make_cold(row()).bits |= cold::kPickUpLoot;
    if (group.kind == SpawnGroup::kNone) group.kind = SpawnGroup::kZombie, group.baby = random_float() < 0.05f;
    if (group.kind == SpawnGroup::kZombie && group.baby) {
        set_baby_zombie(row(), true);
        if (!(static_cast<double>(random_float()) < 0.05)) (void)random_float();  // (the jockey that is not made)
    }
    if (random_float() < special * 0.1f) set_can_break_doors(row(), true);
    if (!becomes &&
        (!populate_equipment(slot, mobs::kClassZombie, special) || !enchant_spawn_equipment(slot, mobs::kClassZombie, special)))
        return;
    if (!halloween_head(slot)) return;
    zombie_attributes(row(), special, reason);
    // Drowned.finalizeSpawn, behind Zombie's: "if (getItemBySlot(OFFHAND).isEmpty() && random.nextFloat() < 0.03f)" a nautilus
    // shell in its other hand, which it is sure to leave (setGuaranteedDrop). (That it comes riding is for one that comes by
    // itself, which none does yet, and for a ruin's: worldgen/mobs.cpp.)
    if (ents_.type[row()] != entity_type::kDrowned || !equipment(row(), item::equip::kOffhand).empty() ||
        !(random_float() < 0.03f))
        return;
    set_mob_item(row(), item::equip::kOffhand, ItemStack(gen::item::kNautilusShell, 1));
    if (row() != kNone) ents_.make_cold(row()).drop_chance[item::equip::kOffhand] = 2.0f;
}

// Zombie.setCanBreakDoors, of a body: it goes through none, and that it would is kept for the day it does.
void Game::body_breaks_doors(u32 row, bool on) {
    if (entity::is_zombie_body(ents_.type[row])) keep_flag(ents_.make_cold(row), "CanBreakDoors", on);
}

// ---------------------------------------------------------------------------- its tag

// Villager, ZombieVillager.addAdditionalSaveData: "store("VillagerData", VillagerData.CODEC, getVillagerData());
// putBoolean("VillagerDataFinalized", getVillagerDataFinalized())", each of every one.
void Game::write_villager_tag(u32 row, nbt::Writer& w) const {
    if (LIKELY(entity::villager_data_of(ents_.type[row]) == entity::kNoData)) return;
    const entity::Cold as_made;
    const entity::Cold& c = ents_.cold(row) ? *ents_.cold(row) : as_made;
    w.begin_compound("VillagerData");
    w.put_string("type", gen::villager_type::kNames[c.villager_type]);
    w.put_string("profession", gen::villager_profession::kNames[c.villager_profession]);
    w.put_int("level", std::max(c.villager_level, 1));
    w.end_compound();
    w.put_byte("VillagerDataFinalized", c.villager_settled);
}

// Zombie.readAdditionalSaveData, of what has no mind to read it (a drowned too: entity::is_zombie_body): "setBaby(
// input.getBooleanOr("IsBaby", false))"; and ZombieVillager's behind it: "conversionTime = input.getIntOr("ConversionTime", -1);
// if (conversionTime != -1) startConverting(input.read("ConversionPlayer", ...), conversionTime)". (What a zombie villager is,
// its trades and the rest are entity::Cold's: server/save/entity_tags.cpp.)
void Game::zombie_body_loaded(u32 row, bool baby, i32 time, const Uuid* starter) {
    baby_zombie_loaded(row, baby);
    if (time != -1) start_curing(row, starter, time);
}

// ...and addAdditionalSaveData. `all`: also what is as it is made (`/data get`); else for a chunk's bytes.
void Game::write_zombie_body_tag(u32 row, nbt::Writer& w, bool all) const {
    if (LIKELY(!entity::is_zombie_body(ents_.type[row]))) return;
    if (const bool baby = baby_zombie(row); all || baby) w.put_byte("IsBaby", baby);
    if (ents_.type[row] != entity_type::kZombieVillager) return;
    const entity::Handle who = ents_.handle(row);
    const auto it = std::find_if(curing_.begin(), curing_.end(), [&](const Curing& c) { return c.who == who; });
    if (all || it != curing_.end()) w.put_int("ConversionTime", it != curing_.end() ? it->left : -1);
    if (it != curing_.end() && it->has_starter) put_uuid(w, "ConversionPlayer", it->starter);
}

}  // namespace server
