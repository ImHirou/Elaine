// SPDX-License-Identifier: GPL-3.0-or-later
// A zombie villager: a villager that a zombie has killed. It is a zombie in all it does (its rows are Zombie's: server/mobs/
// mob_monsters.cpp and the files that names), and keeps what the villager was - of which kind, its trade, what it offered, what
// it had heard of whom, its experience -; weak, and given a golden apple, it is that villager again some minutes later. Ports of
// (26.3):
//   Zombie (killedEntity, convertVillagerToZombieVillager - so a husk's, a drowned's, a zombified piglin's and a zombie
//   villager's), ZombieVillager (tick, mobInteract, startConverting, getConversionProgress, finishConversion,
//   removeWhenFarAway, add / readAdditionalSaveData, setTradeOffers, setGossips, setVillagerXp, initializeZombieVillagerData),
//   VillagerDataHolder (finalizeVillagerType: of which kind either is, by its biome - VillagerType.byBiome),
//   Villager.setLastHurtByMob, and onReputationEventFrom, of ZOMBIE_VILLAGER_CURED and VILLAGER_HURT
// How the one becomes the other is Mob.convertTo's, whatever the mob (Game::convert_mob, server/mobs/mob_animals.cpp).
//
// The other killedEntity there are: Entity's ("return true"), Creeper's (Game::killed_entity, server/mobs/mob_monsters.cpp) and
// Player's, which counts a statistic - there are none here.
//
// What one hands the other it hands as a tag (what_it_keeps), and the villager's class reads it as it reads its own. A zombie
// villager does nothing with its offers and its gossip: they lie in entity::Cold::unread, and its experience behind its mind.
//
// What is NOT here: the advancement of whoever cured one (CURED_ZOMBIE_VILLAGER).
#include <algorithm>

#include "entity/variants.hpp"
#include "item/codec.hpp"
#include "item/trading.hpp"
#include "server/mobs/class_hooks.hpp"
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

namespace {

constexpr u32 kNone = entity::kNone;

constexpr u32 kZombieInfected = 1026, kZombieConverted = 1027;  // LevelEvent.SOUND_ZOMBIE_INFECTED, SOUND_ZOMBIE_CONVERTED
constexpr u8 kConverting = 16;                                  // EntityEvent.ZOMBIE_CONVERTING: a client hears it be cured
constexpr u8 kVillagerAngry = 13;                               // EntityEvent.VILLAGER_ANGRY

BlockPos block_position(const entity::Store& ents, u32 row) {
    return {floor_int(ents.x[row]), floor_int(ents.y[row]), floor_int(ents.z[row])};
}

// GossipType: its name, and by how much one of it weighs.
constexpr struct {
    std::string_view name;
    i32 weight;
} kGossipKinds[] = {{"major_negative", -5}, {"minor_negative", -1}, {"minor_positive", 1}, {"major_positive", 5}, {"trading", 1}};

// A tag as a mob keeps it (entity::Cold::unread), read. Good for as long as `doc` is.
nbt::Tag read(std::span<const u8> bytes, nbt::Doc& doc) {
    return !bytes.empty() && doc.parse(bytes, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone ? doc.root() : nbt::Tag{};
}

// Is this one of GossipContainer.CODEC's list - {Target: a UUID, Type: a GossipType, Value: more than nought}? (One that
// is not is left out, and the others are read: TagValueInput.read.)
bool is_gossip(nbt::Tag e) {
    Uuid whom;
    if (e.type != nbt::kCompound || !uuid_of(e.get("Target"), whom)) return false;
    const nbt::Tag type = e.get("Type"), value = e.get("Value");
    if (type.type != nbt::kString || !value.numeric() || value.int_value() <= 0) return false;
    return std::ranges::any_of(kGossipKinds, [&](const auto& k) { return type.str() == k.name; });
}

// `Gossips`, of what one has heard; `cured_by`: the player it owes its life to. Being cured is worth as much as a villager thinks
// of anybody: "gossips.add(id, MAJOR_POSITIVE, 20); gossips.add(id, MINOR_POSITIVE, 25)" - the most there is of either
// (GossipType.max), whatever it had heard before.
void put_gossips(nbt::Tag heard, const Uuid* cured_by, nbt::Writer& w) {
    static constexpr struct {
        std::string_view type;
        i32 value;
    } kThanks[2] = {{"major_positive", 20}, {"minor_positive", 25}};
    const auto stays = [&](nbt::Tag gossip) {
        if (!is_gossip(gossip)) return false;
        const nbt::Tag type = gossip.get("Type");
        Uuid whom;
        return !(cured_by && uuid_of(gossip.get("Target"), whom) && whom == *cured_by &&
                 (type.str() == kThanks[0].type || type.str() == kThanks[1].type));
    };
    u32 count = cured_by ? 2 : 0;
    if (heard.type == nbt::kList)
        for (const nbt::Tag gossip : heard.elements()) count += stays(gossip);
    w.begin_list("Gossips", count ? nbt::kCompound : nbt::kEnd, count);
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

}  // namespace

template <>
struct ClassCode<struct ZombieVillager> {
    using Own = ZombieVillagerOwn;
    static Own& own_of(ai::Mind& m) { return own<Own>(m, mobs::kClassZombieVillager); }
    static const Own& own_of(const ai::Mind& m) { return own<Own>(m, mobs::kClassZombieVillager); }

    // What a villager or a zombie villager hands the other: `Offers` and `Gossips` where it has any, `Xp` - and `DueTrades`, the
    // offers that it has still to be made (server/mobs/merchants.cpp). As the tag of either has them.
    static void what_it_keeps(Game& g, u32 row, std::vector<u8>& out);
    // ...to a villager that is there now, who has what its tag has not as it was made. `undropped`: what it wears for good, by
    // the place in its inventory.
    static void hand_to_villager(Game& g, u32 row, std::span<const u8> kept, const Uuid* cured_by,
                                 std::span<const ItemStack> undropped);

    static void start(Game& g, u32 row, ai::Mind& m, const Uuid* starter, i32 time);
    static i32 progress(Game& g, u32 row);
    static bool finish(Game& g, u32 row, const Own& how);

    // ---- its hooks
    static bool before(Game& g, u32 slot, u32& row, ai::Mind& m);
    static bool stays(const Game&, u32, const ai::Mind& m) { return own_of(m).converting || own_of(m).xp != 0; }
    static bool interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used);
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag);
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all);
};
using ZombieVillagers = ClassCode<struct ZombieVillager>;

constinit const ClassHooks kHooksZombieVillager = {
    .before = ZombieVillagers::before,
    .stays = ZombieVillagers::stays,
    .loaded = ZombieVillagers::loaded,
    .write = ZombieVillagers::write,
    .interact = ZombieVillagers::interact,
};

// ---------------------------------------------------------------------------- what the one hands the other

void ZombieVillagers::what_it_keeps(Game& g, u32 row, std::vector<u8>& out) {
    const u32 slot = g.ents_.slot[row];
    const bool villager = g.ents_.type[row] == entity_type::kVillager;
    nbt::Doc doc;
    std::vector<u8> said;
    nbt::Tag own;
    if (const ai::Mind* m = g.mind_of(slot); villager && m) {
        // "villager.getOffers()": who was never asked for them has them made now - and may have some still to come.
        g.offers_of(row);
        base::ByteBuf its;
        nbt::Writer w(its);
        w.root(nbt::kCompound);
        g.write_merchant_tag(row, w);
        g.write_own_tag(row, w, true);
        w.end_compound();
        said.assign(its.data, its.data + its.len);
        own = read(said, doc);
    } else if (const entity::Cold* c = g.ents_.cold(row)) {
        own = read(c->unread, doc);
    }
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    for (const std::string_view key : {"Offers", "DueTrades", "Gossips"})
        if (const nbt::Tag t = own.get(key)) w.put_raw(key, t.type, t.bytes());
    // (Of a villager without a mind that has no trade, too: getOffers makes it an empty list.)
    const entity::Cold* c = g.ents_.cold(row);
    const u8 trade = c ? c->villager_profession : u8{gen::villager_profession::kNone};
    if (villager && !own.get("Offers") &&
        (trade == gen::villager_profession::kNone || trade == gen::villager_profession::kNitwit))
        item::offers_to_nbt({}, w, "Offers");
    const ai::Mind* m = g.mind_of(slot);
    w.put_int("Xp", villager ? int_or(own, "Xp", 0) : m ? own_of(*m).xp : 0);
    w.end_compound();
    out.assign(kept.data, kept.data + kept.len);
}

void ZombieVillagers::hand_to_villager(Game& g, u32 row, std::span<const u8> kept, const Uuid* cured_by,
                                       std::span<const ItemStack> undropped) {
    nbt::Doc doc;
    const nbt::Tag own = read(kept, doc);
    base::ByteBuf its;
    nbt::Writer w(its);
    w.root(nbt::kCompound);
    for (const std::string_view key : {"Offers", "DueTrades", "Xp"})
        if (const nbt::Tag t = own.get(key)) w.put_raw(key, t.type, t.bytes());
    put_gossips(own.get("Gossips"), cured_by, w);
    if (const auto n = std::ranges::count_if(undropped, [](const ItemStack& s) { return !s.empty(); }); n != 0) {
        w.begin_list("Inventory", nbt::kCompound, static_cast<u32>(n));
        for (const ItemStack& s : undropped) {
            if (s.empty()) continue;
            w.begin_compound();
            item::stack_to_nbt(s, w);
            w.end_compound();
        }
    }
    w.end_compound();
    ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
    if (!m) {  // (it is kept until there is one: server/save/entity_tags.cpp, kUnread)
        g.ents_.make_cold(row).unread.assign(its.data, its.data + its.len);
        return;
    }
    nbt::Doc whole;
    const nbt::Tag tag = read({its.data, its.len}, whole);
    MerchantTag goods;
    read_merchant_tag(tag, goods);
    g.take_merchant_tag(row, std::move(goods));
    if (const auto fn = hooks_of(g.ents_.type[row]).loaded) fn(g, row, *m, tag);
}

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
    const bool quiet = silent(zombie);
    const entity::Cold was = ents_.cold(row) ? *ents_.cold(row) : entity::Cold{};
    std::vector<u8> kept;
    ZombieVillagers::what_it_keeps(*this, row, kept);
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
    // "setGossips(villager.getGossips().copy()); setTradeOffers(villager.getOffers().copy()); setVillagerXp(villager.
    // getVillagerXp())"
    nbt::Doc doc;
    const nbt::Tag own = read(kept, doc);
    if (ai::Mind* m = mind_of(slot)) ZombieVillagers::own_of(*m).xp = int_or(own, "Xp", 0);
    base::ByteBuf its;
    nbt::Writer w(its);
    w.root(nbt::kCompound);
    for (const std::string_view key : {"Offers", "DueTrades", "Gossips"})
        if (const nbt::Tag t = own.get(key)) w.put_raw(key, t.type, t.bytes());
    w.end_compound();
    c.unread.assign(its.data, its.data + its.len);
    ents_.dirty[made] |= 1u << ed::zombie_villager::kVillagerData;
    if (!quiet) level_event(kZombieInfected, at, 0);
    return false;
}

// ---------------------------------------------------------------------------- ...and the way back

// ZombieVillager.mobInteract: a golden apple - one that is weak takes it, and is a villager in three to five minutes; one that is
// not does nothing with it, and the player does not eat it either. Anything else is Mob's to ask.
bool ZombieVillagers::interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
    const Game::Player& p = g.players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (held.empty() || held.item() != gen::item::kGoldenApple) return false;
    used = Game::Used::kConsume;
    const u32 slot = g.ents_.slot[row];
    if (!g.ents_.effects.has(slot, fx::kWeakness)) return true;
    g.consume(pi, hand);
    const Uuid starter = g.ents_.uuid[pi];
    start(g, row, *g.mind_of(slot), &starter, static_cast<i32>(g.random_int(2401)) + 3600);
    used = Game::Used::kSuccessServer;
    return true;
}

// ZombieVillager.startConverting: it shakes from here on, is weak no more and strong for as long as it takes
// ("Math.min(level().getDifficulty().getId() - 1, 0)": never more than that), and is heard.
void ZombieVillagers::start(Game& g, u32 row, ai::Mind& m, const Uuid* starter, i32 time) {
    Own& o = own_of(m);
    o.conversion_time = time;
    o.has_starter = starter != nullptr;
    o.starter = starter ? *starter : Uuid{};
    o.converting = true;
    g.ents_.set_shown(row, ed::zombie_villager::kConverting, 1);
    g.remove_effect(row, fx::kWeakness);
    if (time > 0)
        g.add_effect(row, entity::Effect{time, static_cast<u8>(fx::kStrength), 0});  // (one of no ticks is over as it comes)
    g.entity_event(row, kConverting);
}

// ZombieVillager.getConversionProgress: a tick is worth one - and one tick in a hundred as many more as iron bars and beds are
// about it, each by a draw, of no more than fourteen.
i32 ZombieVillagers::progress(Game& g, u32 row) {
    i32 amount = 1;
    if (!(g.random_float() < 0.01f)) return amount;
    const i32 x0 = java_int(g.ents_.x[row]) - 4, y0 = java_int(g.ents_.y[row]) - 4, z0 = java_int(g.ents_.z[row]) - 4;
    u32 found = 0;
    for (i32 x = x0; x < x0 + 8 && found < 14; ++x)
        for (i32 y = y0; y < y0 + 8 && found < 14; ++y)
            for (i32 z = z0; z < z0 + 8 && found < 14; ++z) {
                const u32 block = world::block_of(g.world_.block(x, y, z));
                if (!std::binary_search(std::begin(mobs::kCuresZombieVillager), std::end(mobs::kCuresZombieVillager), block))
                    continue;
                if (g.random_float() < 0.3f) ++amount;
                ++found;
            }
    return amount;
}

// ZombieVillager.tick, before the rest of its tick, of one that is on the way back and lives - whether it has an AI or not.
// False: it is a villager now.
bool ZombieVillagers::before(Game& g, u32, u32& row, ai::Mind& m) {
    Own& o = own_of(m);
    if (LIKELY(!o.converting) || g.dead_or_dying(row)) return true;
    o.conversion_time = java_sub(o.conversion_time, progress(g, row));
    return o.conversion_time > 0 || !finish(g, row, Own{o});
}

// ZombieVillager.finishConversion: "convertTo(EntityTypes.VILLAGER, ConversionParams.single(this, false, false), villager ->
// {...})". False: none could be made, and it tries again with its next tick. `how`: what it was, for it is gone by the end.
bool ZombieVillagers::finish(Game& g, u32 row, const Own& how) {
    entity::Store& ents = g.ents_;
    const BlockPos at = block_position(ents, row);
    const bool quiet = g.silent(row);
    const double x = ents.x[row], y = ents.y[row], z = ents.z[row];
    const entity::Cold was = ents.cold(row) ? *ents.cold(row) : entity::Cold{};
    std::vector<u8> kept;
    what_it_keeps(g, row, kept);
    const u32 slot = g.convert_mob(row, entity_type::kVillager, false, false);
    if (slot == kNone) return false;
    // Mob.dropPreservedEquipment(level, stack -> !EnchantmentHelper.has(stack, PREVENT_ARMOR_CHANGE)): what it is sure to leave -
    // what it picked up - lies where it stood; what it cannot take off is the villager's, who carries it ("villager.getSlot(slot.
    // getIndex() + 300).set(...)": of two of one index the last - in vanilla whichever its HashSet has there). The rest of what
    // it wore is gone.
    static constexpr u8 kIndex[item::equip::kCount] = {0, 1, 0, 1, 2, 3, 0, 0};  // EquipmentSlot.getIndex
    ItemStack undropped[4];
    for (u32 s = 0; s < item::equip::kCount; ++s) {
        if (was.worn[s].empty()) continue;
        if (was.worn[s].enchantment_level(reg::enchantment::kBindingCurse))
            undropped[kIndex[s]] = was.worn[s];
        else if (was.drop_chance[s] > 1.0f)
            g.spawn_item(was.worn[s], x, y, z, 10);
    }
    // "level.getPlayerByUUID(conversionStarter)": who cured it, if they are here to be thanked (onReputationEvent).
    const auto here = [&] {
        for (u32 pi = 0; pi < g.players_.size(); ++pi)
            if (ents.uuid[pi] == how.starter) return true;
        return false;
    };
    // "villager.setVillagerDataFinalized(getVillagerDataFinalized()); villager.setVillagerData(getVillagerData())": one that was
    // never told what it is, is of its biome's kind in the end (finalizeSpawn, below).
    u32 made = ents.by_slot(slot);
    entity::Cold& c = ents.make_cold(made);
    c.be_villager(entity_type::kVillager, was.villager_type, was.villager_profession, was.villager_level);
    c.villager_settled = was.villager_settled;
    if (c.villager_level) ents.dirty[made] |= 1u << ed::villager::kVillagerData;
    // (Villager's constructor: "setCanPickUpLoot(true)" - and preserveCanPickUpLoot is not asked for. Which hand it uses is drawn
    // anew.)
    c.bits = static_cast<u16>((c.bits | cold::kPickUpLoot) & ~cold::kLeftHanded);
    hand_to_villager(g, made, kept, how.has_starter && here() ? &how.starter : nullptr, undropped);
    // "villager.finalizeSpawn(level, ..., CONVERSION, null)"
    g.finalize_spawn(slot, nullptr, SpawnReason::kConversion);
    if ((made = ents.by_slot(slot)) != kNone) g.add_effect(made, entity::Effect{200, static_cast<u8>(fx::kNausea), 0});
    if (!quiet) g.level_event(kZombieConverted, at, 0);
    return true;
}

// ZombieVillager.readAdditionalSaveData, behind Zombie's. (What it is - VillagerData - is read with everything else that is seen
// of it: server/save/entity_tags.cpp.) What is wrong with an offer or a gossip is left out.
void ZombieVillagers::loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
    base::ByteBuf kept;
    nbt::Writer w(kept);
    w.root(nbt::kCompound);
    const usize none = kept.len;
    if (const nbt::Tag offers = tag.get("Offers"); offers.type == nbt::kCompound)
        item::offers_to_nbt(item::offers_from_nbt(offers), w, "Offers");
    if (const nbt::Tag due = tag.get("DueTrades"); due.type == nbt::kList) w.put_raw("DueTrades", due.type, due.bytes());
    if (const nbt::Tag gossips = tag.get("Gossips"); gossips.type == nbt::kList) put_gossips(gossips, nullptr, w);
    const bool any = kept.len != none;
    w.end_compound();
    if (any)
        g.ents_.make_cold(row).unread.assign(kept.data, kept.data + kept.len);
    else if (g.ents_.cold(row))
        g.ents_.make_cold(row).unread.clear();
    // "if (conversionTime != -1) startConverting(input.read("ConversionPlayer", UUIDUtil.CODEC).orElse(null), conversionTime);
    // else { getEntityData().set(DATA_CONVERTING_ID, false); villagerConversionTime = -1; }"
    Own& o = own_of(m);
    o.xp = int_or(tag, "Xp", 0);
    if (const i32 time = int_or(tag, "ConversionTime", -1); time != -1) {
        Uuid starter;
        const bool known = uuid_of(tag.get("ConversionPlayer"), starter);
        start(g, row, m, known ? &starter : nullptr, time);
    } else {
        o.converting = false;
        o.conversion_time = -1;
        g.ents_.set_shown(row, ed::zombie_villager::kConverting, 0);
    }
}

// ...and addAdditionalSaveData. (Its offers and its gossip are written with whatever else an entity keeps so: write_cold_tag.)
void ZombieVillagers::write(const Game&, u32, const ai::Mind& m, nbt::Writer& w, bool all) {
    const Own& o = own_of(m);
    if (all || o.converting) w.put_int("ConversionTime", o.converting ? o.conversion_time : -1);
    if (o.has_starter) put_uuid(w, "ConversionPlayer", o.starter);
    if (all || o.xp != 0) w.put_int("Xp", o.xp);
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
    i32 of_kind[std::size(kGossipKinds)] = {};  // (GossipContainer.update: of one kind said twice of somebody, the last)
    for (const nbt::Tag gossip : heard.elements()) {
        Uuid whom;
        if (gossip.type != nbt::kCompound || !uuid_of(gossip.get("Target"), whom) || whom != of) continue;
        const nbt::Tag type = gossip.get("Type"), value = gossip.get("Value");
        for (u32 k = 0; k < std::size(kGossipKinds) && type.type == nbt::kString; ++k)
            if (type.str() == kGossipKinds[k].name) of_kind[k] = value.numeric() ? value.int_value() : 0;
    }
    u32 all = 0;
    for (u32 k = 0; k < std::size(kGossipKinds); ++k)
        all += static_cast<u32>(of_kind[k]) * static_cast<u32>(kGossipKinds[k].weight);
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

}  // namespace server
