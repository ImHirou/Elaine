// SPDX-License-Identifier: GPL-3.0-or-later
// Attributes: what vanilla keeps in an AttributeMap for every living entity (26.3:
// net.minecraft.world.entity.ai.attributes) - how fast it is, how hard gravity pulls it, how far
// its arm reaches. A port, and right when it gives vanilla's bits: an attribute's value is a sum
// in an order (AttributeInstance.calculateValue), and the order is that of a hash map of fastutil.
//
// Layout. Nearly every entity is what its type's supplier makes it, so that is what costs nothing:
//
//   Head (16 bytes a slot)   which instances exist (AttributeMap.attributes: an instance is made
//                            the first time it is asked for - and whoever is told of attributes is
//                            told of those, and they are what is saved), which of them clients have
//                            not been told yet (attributesToSync), and where its Own is.
//   Own (few entities)       the instances that are not their supplier's any more: a base that was
//                            set, modifiers. An entity without one holds no value at all - what an
//                            attribute of it is worth is its supplier's base (gen::attribute::kBase).
//
// Nothing here is walked by a tick: a value is read by slot where it is used, and what the tick
// reads of every entity - gravity, the height of a step - comes from its type unless a bit of the
// game's says the entity has values of its own (server/entities/attributes.cpp).
//
// What is not vanilla's: the bonus Mob.finalizeSpawn gives every mob's follow_range is not kept
// as a modifier but made of the mob's UUID when it is asked for (`implicit_bonus`) - a mob that
// nobody changed needs no Own for it, and spawning or loading one allocates nothing.
//
// Tick thread only.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP

namespace world::older {
class Numbers;  // world/older.hpp
}

namespace entity {

class Store;
namespace attr = proto::gen::attribute;

// What a client reads of an entity it merely sees - one it neither is, nor looks through, nor
// rides (read off the 26.3 client): its size (LivingEntityRenderer.extractRenderState,
// refreshDimensions), how far its name shows (LivingEntityRenderer.extractNameTags: the named
// entity's, not the viewer's), its health as a share of the most it can have (Wolf.getTailAngle,
// IronGolem.getCrackiness), and how far it reaches with a brush (BrushItem.onUseTick, which a
// client runs for every player it sees). Those go to whoever sees the entity; the rest only to
// the entity's own client and to whoever looks through it (Camera.tickFov reads the speed of the
// player it is in). Vanilla sends all of kSyncable to everyone: 45 bytes to each viewer whenever
// anybody starts or stops sprinting.
inline constexpr u64 kShown = (1ull << attr::kScale) | (1ull << attr::kNameTagDistance) | (1ull << attr::kBelowNameDistance) |
                              (1ull << attr::kMaxHealth) | (1ull << attr::kBlockInteractionRange);

// RangedAttribute.sanitizeValue.
double sanitize(u32 attribute, double value);
// Identifier.hashCode of "namespace:path".
i32 identifier_hash(std::string_view id);
// An attribute by its name ("minecraft:gravity"); attr::kCount: there is none.
u32 find_attribute(std::string_view name);
// AttributeModifier.Operation by the name a tag spells it by; attr::kOperations: there is none.
u32 find_operation(std::string_view name);

// AttributeModifier.
struct Modifier {
    double amount = 0;
    std::string_view fixed;      // its id, where it is one the game's own code names (static storage)...
    std::string name;            // ...or anybody's: "namespace:path"
    i32 hash = 0;                // Identifier.hashCode: where it lies in the map of its operation
    u8 op = 0;                   // attr::kAddValue...
    const void* same = nullptr;  // the static object it is, if it is one: what addOrUpdateTransientModifier compares

    std::string_view id() const { return fixed.empty() ? std::string_view(name) : fixed; }
};
Modifier make_modifier(std::string_view id, double amount, u32 op);  // `id` as Identifier.toString writes it
Modifier fixed_modifier(const attr::Modifier& m);                    // one of gen::attribute's

// Object2ObjectOpenHashMap<Identifier, AttributeModifier> (fastutil 8.5.18), for the one thing it
// decides: the order its values come in, which is the order an attribute's modifiers are summed
// in. A table of 32 slots that doubles when the 25th key goes in and halves again under a
// quarter full; a key lies at mix(hash) & mask or in the next free slot; a removal moves the
// keys behind it back (shiftKeys); a new table is filled from the old one's last slot down.
class OpMap {
  public:
    bool empty() const { return list_.empty(); }
    u32 size() const { return static_cast<u32>(list_.size()); }
    void put(const Modifier& m);  // Map.put: the value of a key that is there, or a new key
    bool remove(std::string_view id, i32 hash);
    // The values as an iterator hands them out: the slots from the last down.
    template <class F>
    void each(F&& f) const {
        for (usize pos = table_.size(); pos-- != 0;)
            if (table_[pos]) f(list_[table_[pos] - 1]);
    }

  private:
    u32 find(std::string_view id, i32 hash) const;  // its slot, or the free one it would take
    void rehash(u32 n);
    std::vector<Modifier> list_;
    std::vector<u32> table_;  // a power of two of slots: index into list_ + 1, 0 = free
};

// AttributeInstance, of an attribute that is not what its supplier made it. modifierById,
// permanentModifiers and modifiersByOperation are three maps in vanilla and three here, because
// they do not always hold the same: loading a tag (apply) puts a modifier into the map of its
// operation without taking the one of that id out of another's.
struct Instance {
    u8 attribute = 0;
    double base = 0;
    double value = 0;                 // calculateValue, kept
    std::vector<Modifier> by_id;      // an array map: in the order they came - the order on the wire
    std::vector<Modifier> permanent;  // the same: what is saved
    OpMap ops[attr::kOperations];     // what is summed
    void calculate();
};

class Attributes {
  public:
    explicit Attributes(const Store& store) : store_(store) {}

    // ---- an entity comes and goes (Store::create / destroy)
    void create(u32 slot, u32 type);
    void destroy(u32 slot);

    // ---- AttributeMap, read. `a` is an attribute id; an entity that is not alive has none.
    bool living(u32 slot) const { return slot < head_.size() && head_[slot].supplier != attr::kNoSupplier; }
    bool has(u32 slot, u32 a) const { return living(slot) && ((attr::kHas[head_[slot].supplier] >> a) & 1); }  // hasAttribute
    double value(u32 slot, u32 a) const;                                                                       // getValue
    double base(u32 slot, u32 a) const;                                                                        // getBaseValue
    bool has_modifier(u32 slot, u32 a, std::string_view id) const;
    bool modifier_value(u32 slot, u32 a, std::string_view id, double& out) const;  // getModifierValue
    u64 touched(u32 slot) const { return slot < head_.size() ? head_[slot].touched : 0; }
    u64 to_sync(u32 slot) const { return slot < head_.size() ? head_[slot].to_sync : 0; }
    void synced(u32 slot) { head_[slot].to_sync = 0; }
    // Of the two that say who is on whose locator bar (1 waypoint_transmit_range, 2 waypoint_receive_range), which are dirty
    // since that was asked last: no client is told of them, and to write what one is already is news of it (Game::Locator).
    u8 take_ranges(u32 slot) {
        const u8 which = static_cast<u8>(head_[slot].ranges);
        head_[slot].ranges = 0;
        return which;
    }
    bool implicit_bonus(u32 slot) const { return slot < head_.size() && head_[slot].implicit_bonus; }
    // The modifiers of an instance in the order vanilla lists them: all of them (getModifiers:
    // the wire), or the permanent ones (pack: what is saved). f(id, amount, operation).
    template <class F>
    void each_modifier(u32 slot, u32 a, bool permanent_only, F&& f) const {
        if (a == attr::kFollowRange && implicit_bonus(slot))
            return f(attr::kRandomSpawnBonus, bonus_of(slot), attr::kAddMultipliedBase);
        if (const Instance* in = instance(slot, a))
            for (const Modifier& m : permanent_only ? in->permanent : in->by_id) f(m.id(), m.amount, static_cast<u32>(m.op));
    }
    // Bytes of an entity's modifiers as a packet carries them: what the cap of server/entities/attributes.cpp counts.
    u32 weight(u32 slot) const;
    // ...as each of them counts, and what one entity may have of them, whoever gives it any - a tag, a command, a stack, the
    // block in a sulfur cube: vanilla has no end to it, and one update_attributes has to fit a frame. (Chosen without a
    // measurement.)
    static constexpr u32 weight_of(std::string_view id) { return static_cast<u32>(id.size()) + 24; }
    static constexpr u32 kMostWeight = 8192;

    // ---- AttributeMap, written. Each makes the instance exist (getInstance), and what it leaves
    // dirty is in to_sync() afterwards. Only for attributes the entity has(); and only through
    // the game's one way in (server/entities/attributes.cpp), which is what tells the tracker and the tick.
    bool touch(u32 slot, u32 a);               // getInstance alone; true: it was made now
    void set_base(u32 slot, u32 a, double v);  // AttributeInstance.setBaseValue
    void reset_base(u32 slot, u32 a);          // AttributeMap.resetBaseValue: of an instance that exists
    // addTransientModifier / addPermanentModifier: one of an id that is not there (has_modifier).
    void add_modifier(u32 slot, u32 a, Modifier m, bool permanent);
    void add_or_update_transient(u32 slot, u32 a, const attr::Modifier& m);  // addOrUpdateTransientModifier
    bool remove_modifier(u32 slot, u32 a, std::string_view id);              // true: there was one
    // What an entity wears is another: the modifiers of the ids that are `gone` go, and those that `come` come, each in the place
    // of any of its id - removeModifier and addTransientModifier of each, one after the other, but what they come to is worked
    // out once, behind the last.
    void change_modifiers(u32 slot, u32 a, std::span<const std::string_view> gone, std::span<const Modifier> come);
    // AttributeInstance.apply, what loading a tag does: the base as it is written, the modifiers
    // put - as permanent ones - over what is there.
    void apply(u32 slot, u32 a, double base, std::span<const Modifier> modifiers);
    // An instance that exists is to be told again (a new AttributeMap's, as assignBaseValues leaves it: dirty).
    void resync(u32 slot, u32 a) { dirty(slot, a); }
    // Mob.finalizeSpawn: follow_range, with the bonus every mob draws.
    void give_spawn_bonus(u32 slot);

    // What a chunk and a player's file keep of it (AttributeMap.pack: the instances that exist,
    // each with its base and its permanent modifiers), and take back - which is apply, and leaves
    // every one of them dirty. False: bytes this build does not know; nothing was taken then.
    void save(u32 slot, base::ByteBuf& out) const;
    bool load(u32 slot, proto::Reader& r);
    static bool readable(std::span<const u8> bytes);  // are these such bytes, whole and nothing more?
    // Such bytes of an older version's file, with the attributes numbered as they are now: appended to `out`. False, and nothing
    // appended: they are what they were - or no such bytes, which whoever reads them finds.
    static bool now(std::span<const u8> bytes, const world::older::Numbers& old, base::ByteBuf& out);

    const Instance* instance(u32 slot, u32 a) const;  // null: its supplier's (or the bonus alone)

  private:
    struct Head {
        u64 touched : 40;  // bit = attribute: its instance exists
        u64 own : 24;      // its Own + 1; 0: every instance is its supplier's
        u64 to_sync : 40;  // the instances clients have not been told of (attributesToSync)
        u64 supplier : 8;  // a row of attr::kBase; kNoSupplier: not alive
        u64 implicit_bonus : 1;
        u64 ranges : 2;  // take_ranges
        u64 spare : 13;
    };
    static_assert(sizeof(Head) == 16);
    struct Own {
        std::vector<Instance> instances;
    };

    Instance& writable(u32 slot, u32 a);  // the instance, made if need be - and the bonus made a modifier
    bool dirty(u32 slot, u32 a);          // AttributeInstance.setDirty -> AttributeMap.onAttributeModified
    double bonus_of(u32 slot) const;
    Modifier bonus_modifier(u32 slot) const;

    const Store& store_;
    std::vector<Head> head_;  // by slot
    std::vector<Own> own_;
    std::vector<u32> own_free_;
};

}  // namespace entity
