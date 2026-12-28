// SPDX-License-Identifier: GPL-3.0-or-later
#include "entity/attributes.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

#include "entity/store.hpp"
#include "proto/identifier.hpp"
#include "world/older.hpp"

namespace entity {

namespace {

// `new Object2ObjectOpenHashMap()` is (16, 0.75f): HashCommon.arraySize makes that 32 slots, and
// that is its minN - it never has fewer.
constexpr u32 kMinTable = 32;

u32 mix(i32 hash) {  // HashCommon.mix: h * -1640531527, then h ^ (h >>> 16)
    const u32 h = static_cast<u32>(hash) * 0x9E3779B9u;
    return h ^ (h >> 16);
}
u32 max_fill(u32 n) { return std::min((n * 3 + 3) / 4, n - 1); }  // HashCommon.maxFill(n, 0.75f)
u32 array_size(u32 expected) {                                    // HashCommon.arraySize(expected, 0.75f)
    return std::max(2u, std::bit_ceil((expected * 4 + 2) / 3));
}

double java_min(double a, double b) {  // Math.min
    if (a != a) return a;
    if (a == 0.0 && b == 0.0 && std::signbit(b)) return b;
    return a <= b ? a : b;
}

bool same_bits(double a, double b) { return std::bit_cast<u64>(a) == std::bit_cast<u64>(b); }

Modifier* find_in(std::vector<Modifier>& list, std::string_view id) {
    for (Modifier& m : list)
        if (m.id() == id) return &m;
    return nullptr;
}
const Modifier* find_in(const std::vector<Modifier>& list, std::string_view id) {
    for (const Modifier& m : list)
        if (m.id() == id) return &m;
    return nullptr;
}
// Object2ObjectArrayMap.put: the value of a key that is there, where it is; a new key at the end.
void put_in(std::vector<Modifier>& list, const Modifier& m) {
    if (Modifier* at = find_in(list, m.id()))
        *at = m;
    else
        list.push_back(m);
}
void erase_from(std::vector<Modifier>& list, std::string_view id) {  // ...remove: the rest keep their order
    for (usize i = 0; i < list.size(); ++i) {
        if (list[i].id() != id) continue;
        list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
        return;
    }
}

// RandomSource.triangle(0, 0.11485000000000001) of Mob.finalizeSpawn - not drawn and kept, but
// made of the mob's UUID, the same every time it is asked (splitmix64 of each half, to [0, 1)).
double spawn_bonus(Uuid id) {
    const auto unit = [](u64 x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return static_cast<double>((x ^ (x >> 31)) >> 11) * 0x1.0p-53;
    };
    return 0.11485000000000001 * (unit(id.hi) - unit(id.lo));
}

constexpr u8 kSavedBonus = 1;          // save(): the flags byte
constexpr u32 kSavedModifiers = 1024;  // ...and the most modifiers of one instance load() takes

bool read_varlong(proto::Reader& r, u64& out) {
    out = 0;
    for (u32 shift = 0; shift < 64; shift += 7) {
        const u8 b = r.u8v();
        if (!r.ok) return false;
        out |= static_cast<u64>(b & 0x7F) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------- values and names

double sanitize(u32 attribute, double value) {
    const attr::Info& info = attr::kInfo[attribute];
    if (value != value) return info.min;                             // "if (Double.isNaN(value)) return this.minValue"
    return value < info.min ? info.min : java_min(value, info.max);  // Mth.clamp
}

i32 identifier_hash(std::string_view id) {
    const auto string_hash = [](std::string_view s) {  // String.hashCode: an identifier is ASCII
        u32 h = 0;
        for (const char c : s) h = 31 * h + static_cast<u8>(c);
        return h;
    };
    const usize colon = id.find(':');
    const std::string_view ns = colon == std::string_view::npos ? std::string_view("minecraft") : id.substr(0, colon);
    const std::string_view path = colon == std::string_view::npos ? id : id.substr(colon + 1);
    return static_cast<i32>(31 * string_hash(ns) + string_hash(path));
}

u32 find_attribute(std::string_view name) {
    const auto at = std::lower_bound(std::begin(attr::kByName), std::end(attr::kByName), name,
                                     [](u8 id, std::string_view n) { return attr::kInfo[id].name < n; });
    return at != std::end(attr::kByName) && attr::kInfo[*at].name == name ? *at : attr::kCount;
}

u32 find_operation(std::string_view name) {
    for (u32 op = 0; op < attr::kOperations; ++op)
        if (attr::kOperationNames[op] == name) return op;
    return attr::kOperations;
}

Modifier make_modifier(std::string_view id, double amount, u32 op) {
    Modifier m;
    m.amount = amount;
    m.name.assign(id);
    m.hash = identifier_hash(id);
    m.op = static_cast<u8>(op);
    return m;
}

Modifier fixed_modifier(const attr::Modifier& fixed) {
    Modifier m;
    m.amount = fixed.amount;
    m.fixed = fixed.id;
    m.hash = identifier_hash(fixed.id);
    m.op = fixed.operation;
    m.same = &fixed;
    return m;
}

// ---------------------------------------------------------------------------- the map of an operation

u32 OpMap::find(std::string_view id, i32 hash) const {
    const u32 mask = static_cast<u32>(table_.size()) - 1;
    u32 pos = mix(hash) & mask;
    while (table_[pos] && list_[table_[pos] - 1].id() != id) pos = (pos + 1) & mask;
    return pos;
}

void OpMap::put(const Modifier& m) {
    if (table_.empty()) table_.assign(kMinTable, 0);
    const u32 pos = find(m.id(), m.hash);
    if (table_[pos]) {
        list_[table_[pos] - 1] = m;
        return;
    }
    list_.push_back(m);
    table_[pos] = static_cast<u32>(list_.size());
    // insert: "if (size++ >= maxFill) rehash(arraySize(size + 1, f))" - the size before this key
    if (list_.size() - 1 >= max_fill(static_cast<u32>(table_.size()))) rehash(array_size(static_cast<u32>(list_.size()) + 1));
}

bool OpMap::remove(std::string_view id, i32 hash) {
    if (table_.empty()) return false;
    u32 pos = find(id, hash);
    if (!table_[pos]) return false;
    const u32 gone = table_[pos] - 1;
    const u32 n = static_cast<u32>(table_.size()), mask = n - 1;
    // shiftKeys: every key behind the hole that may lie in it, or before it, moves up into it.
    for (bool shifting = true; shifting;) {
        const u32 last = pos;
        pos = (pos + 1) & mask;
        for (;;) {
            if (!table_[pos]) {
                table_[last] = 0;
                shifting = false;
                break;
            }
            const u32 home = mix(list_[table_[pos] - 1].hash) & mask;
            if (last <= pos ? last >= home || home > pos : last >= home && home > pos) {
                table_[last] = table_[pos];
                break;
            }
            pos = (pos + 1) & mask;
        }
    }
    // Out of the list: the last entry takes its index, and the slot that names it is told.
    const u32 last_index = static_cast<u32>(list_.size()) - 1;
    if (gone != last_index) {
        u32 at = mix(list_[last_index].hash) & mask;
        while (table_[at] != last_index + 1) at = (at + 1) & mask;
        table_[at] = gone + 1;
        list_[gone] = std::move(list_[last_index]);
    }
    list_.pop_back();
    // removeEntry: "if (n > minN && size < maxFill / 4 && n > DEFAULT_INITIAL_SIZE) rehash(n / 2)"
    if (n > kMinTable && list_.size() < max_fill(n) / 4) rehash(n / 2);
    return true;
}

// rehash: the keys of the old table from its last slot down, each into the first free slot from
// its own on.
void OpMap::rehash(u32 n) {
    std::vector<u32> fresh(n, 0);
    const u32 mask = n - 1;
    for (usize i = table_.size(); i-- != 0;) {
        if (!table_[i]) continue;
        u32 pos = mix(list_[table_[i] - 1].hash) & mask;
        while (fresh[pos]) pos = (pos + 1) & mask;
        fresh[pos] = table_[i];
    }
    table_ = std::move(fresh);
}

// AttributeInstance.calculateValue. Three sums, each in the order its map hands its values out;
// a statement an operation, as vanilla writes them.
void Instance::calculate() {
    double sum = base;
    ops[attr::kAddValue].each([&](const Modifier& m) { sum = sum + m.amount; });
    double result = sum;
    ops[attr::kAddMultipliedBase].each([&](const Modifier& m) { result = result + sum * m.amount; });
    ops[attr::kAddMultipliedTotal].each([&](const Modifier& m) { result = result * (1.0 + m.amount); });
    value = sanitize(attribute, result);
}

// ---------------------------------------------------------------------------- an entity's

void Attributes::create(u32 slot, u32 type) {
    if (slot >= head_.size()) {
        Head none{};
        none.supplier = attr::kNoSupplier;
        head_.resize(static_cast<usize>(slot) + 1, none);
    }
    destroy(slot);
    head_[slot].supplier = attr::kSupplierOf[type];
}

void Attributes::destroy(u32 slot) {
    if (slot >= head_.size()) return;
    Head& h = head_[slot];
    if (h.own) {
        own_[h.own - 1].instances.clear();
        own_free_.push_back(static_cast<u32>(h.own));
    }
    h = Head{};
    h.supplier = attr::kNoSupplier;
}

const Instance* Attributes::instance(u32 slot, u32 a) const {
    if (slot >= head_.size() || !head_[slot].own) return nullptr;
    for (const Instance& in : own_[head_[slot].own - 1].instances)
        if (in.attribute == a) return &in;
    return nullptr;
}

double Attributes::bonus_of(u32 slot) const { return spawn_bonus(store_.uuid[store_.by_slot(slot)]); }

Modifier Attributes::bonus_modifier(u32 slot) const {
    Modifier m;
    m.amount = bonus_of(slot);
    m.fixed = attr::kRandomSpawnBonus;
    m.hash = identifier_hash(attr::kRandomSpawnBonus);
    m.op = attr::kAddMultipliedBase;
    return m;
}

double Attributes::value(u32 slot, u32 a) const {
    DCHECK(has(slot, a));
    if (const Instance* in = instance(slot, a)) return in->value;
    const Head& h = head_[slot];
    const double base = attr::kBase[h.supplier][a];
    if (UNLIKELY(a == attr::kFollowRange && h.implicit_bonus)) return sanitize(a, base + base * bonus_of(slot));
    return base;  // (inside its range: tools/mcgen/gen_attributes.py stops at a supplier whose is not)
}

double Attributes::base(u32 slot, u32 a) const {
    DCHECK(has(slot, a));
    if (const Instance* in = instance(slot, a)) return in->base;
    return attr::kBase[head_[slot].supplier][a];
}

bool Attributes::has_modifier(u32 slot, u32 a, std::string_view id) const {
    if (a == attr::kFollowRange && implicit_bonus(slot)) return id == attr::kRandomSpawnBonus;
    const Instance* in = instance(slot, a);
    return in && find_in(in->by_id, id);
}

bool Attributes::modifier_value(u32 slot, u32 a, std::string_view id, double& out) const {
    if (a == attr::kFollowRange && implicit_bonus(slot)) {
        if (id != attr::kRandomSpawnBonus) return false;
        out = bonus_of(slot);
        return true;
    }
    const Instance* in = instance(slot, a);
    const Modifier* m = in ? find_in(in->by_id, id) : nullptr;
    if (m) out = m->amount;
    return m != nullptr;
}

u32 Attributes::weight(u32 slot) const {
    if (slot >= head_.size() || !head_[slot].own) return 0;
    u32 bytes = 0;
    for (const Instance& in : own_[head_[slot].own - 1].instances)
        for (const Modifier& m : in.by_id) bytes += static_cast<u32>(m.id().size()) + 24;
    return bytes;
}

// AttributeInstance.setDirty -> AttributeMap.onAttributeModified.
bool Attributes::dirty(u32 slot, u32 a) {
    static_assert(attr::kWaypointReceiveRange == attr::kWaypointTransmitRange + 1 &&
                  ((attr::kSyncable >> attr::kWaypointTransmitRange) & 3) == 0);
    if ((attr::kSyncable >> a) & 1)
        head_[slot].to_sync |= 1ull << a;
    else if (a - attr::kWaypointTransmitRange < 2)
        head_[slot].ranges |= 1u << (a - attr::kWaypointTransmitRange);
    return true;
}

// AttributeMap.getInstance: an instance that is made is a copy of its supplier's, and dirty.
bool Attributes::touch(u32 slot, u32 a) {
    DCHECK(has(slot, a));
    Head& h = head_[slot];
    if ((h.touched >> a) & 1) return false;
    h.touched |= 1ull << a;
    return dirty(slot, a);
}

Instance& Attributes::writable(u32 slot, u32 a) {
    Head& h = head_[slot];
    if (!h.own) {
        if (!own_free_.empty()) {
            h.own = own_free_.back();
            own_free_.pop_back();
        } else {
            own_.emplace_back();
            h.own = static_cast<u32>(own_.size());
        }
    }
    Own& own = own_[h.own - 1];
    for (Instance& in : own.instances)
        if (in.attribute == a) return in;
    Instance& in = own.instances.emplace_back();
    in.attribute = static_cast<u8>(a);
    in.base = in.value = attr::kBase[h.supplier][a];
    if (a == attr::kFollowRange && h.implicit_bonus) {  // the bonus becomes the modifier it stood for
        const Modifier m = bonus_modifier(slot);
        h.implicit_bonus = 0;
        in.by_id.push_back(m);
        in.permanent.push_back(m);
        in.ops[m.op].put(m);
        in.calculate();
    }
    return in;
}

void Attributes::set_base(u32 slot, u32 a, double v) {
    touch(slot, a);
    if (v == base(slot, a)) return;  // "if (baseValue == this.baseValue) return" - which a NaN never is
    Instance& in = writable(slot, a);
    in.base = v;
    in.calculate();
    dirty(slot, a);
}

// AttributeMap.resetBaseValue: "inst = attributes.get(a); if (inst != null) inst.setBaseValue(...)" -
// an instance nobody made is not made for it.
void Attributes::reset_base(u32 slot, u32 a) {
    if ((head_[slot].touched >> a) & 1) set_base(slot, a, attr::kBase[head_[slot].supplier][a]);
}

void Attributes::add_modifier(u32 slot, u32 a, Modifier m, bool permanent) {
    DCHECK(!has_modifier(slot, a, m.id()));
    touch(slot, a);
    Instance& in = writable(slot, a);
    in.ops[m.op].put(m);
    if (permanent) put_in(in.permanent, m);
    in.by_id.push_back(std::move(m));
    in.calculate();
    dirty(slot, a);
}

// "old = modifierById.put(id, m); if (m == old) return; getModifiers(m.operation()).put(id, m);
// setDirty()" - the comparison is of objects, and the one it is called with is always a static.
// (One of that id and another operation stays in that operation's map: a modifier nobody can
// name any more, summed all the same.)
void Attributes::add_or_update_transient(u32 slot, u32 a, const attr::Modifier& fixed) {
    touch(slot, a);
    if (const Instance* now = instance(slot, a)) {
        const Modifier* old = find_in(now->by_id, fixed.id);
        if (old && old->same == &fixed) return;
    }
    Instance& in = writable(slot, a);
    const Modifier m = fixed_modifier(fixed);
    put_in(in.by_id, m);
    in.ops[m.op].put(m);
    in.calculate();
    dirty(slot, a);
}

void Attributes::change_modifiers(u32 slot, u32 a, std::span<const std::string_view> gone, std::span<const Modifier> come) {
    touch(slot, a);
    // (An instance that is its supplier's still has nothing to lose - but for the bonus that is not written down.)
    if (come.empty() && !instance(slot, a) &&
        !(a == attr::kFollowRange && implicit_bonus(slot) &&
          std::find(gone.begin(), gone.end(), attr::kRandomSpawnBonus) != gone.end()))
        return;
    Instance& in = writable(slot, a);
    // What goes is marked, and taken out of the list at the end: the others keep their order, and nothing moves meanwhile.
    std::vector<u8> out(in.by_id.size(), 0);
    out.reserve(in.by_id.size() + come.size());
    const auto take = [&](std::string_view id, i32 hash) {
        for (usize i = 0; i < in.by_id.size(); ++i) {
            const Modifier& m = in.by_id[i];
            if (m.hash != hash || out[i] || m.id() != id) continue;
            in.ops[m.op].remove(id, hash);
            erase_from(in.permanent, id);
            out[i] = 1;
            return;
        }
    };
    in.by_id.reserve(in.by_id.size() + come.size());
    for (const std::string_view id : gone) take(id, identifier_hash(id));
    for (const Modifier& m : come) {
        take(m.id(), m.hash);
        in.ops[m.op].put(m);
        in.by_id.push_back(m);
        out.push_back(0);
    }
    if (come.empty() && std::find(out.begin(), out.end(), 1) == out.end()) return;  // (nothing of it is another: nobody is told)
    usize kept = 0;
    for (usize i = 0; i < in.by_id.size(); ++i) {
        if (out[i]) continue;
        if (kept != i) in.by_id[kept] = std::move(in.by_id[i]);
        ++kept;
    }
    in.by_id.resize(kept);
    in.calculate();
    dirty(slot, a);
}

bool Attributes::remove_modifier(u32 slot, u32 a, std::string_view id) {
    touch(slot, a);
    if (!has_modifier(slot, a, id)) return false;
    Instance& in = writable(slot, a);
    const Modifier* m = find_in(in.by_id, id);
    in.ops[m->op].remove(id, m->hash);
    erase_from(in.permanent, id);
    erase_from(in.by_id, id);
    in.calculate();
    dirty(slot, a);
    return true;
}

void Attributes::apply(u32 slot, u32 a, double base, std::span<const Modifier> modifiers) {
    touch(slot, a);
    // Its own bonus said back to it - an egg's mob is saved and loaded where it stands - is that bonus still.
    if (a == attr::kFollowRange && head_[slot].implicit_bonus && same_bits(base, attr::kBase[head_[slot].supplier][a]) &&
        modifiers.size() == 1 && modifiers[0].id() == attr::kRandomSpawnBonus && modifiers[0].op == attr::kAddMultipliedBase &&
        same_bits(modifiers[0].amount, bonus_of(slot))) {
        dirty(slot, a);
        return;
    }
    // What says nothing but what the supplier says needs no instance of its own to say it.
    if (!modifiers.empty() || instance(slot, a) || (a == attr::kFollowRange && head_[slot].implicit_bonus) ||
        !same_bits(base, attr::kBase[head_[slot].supplier][a])) {
        Instance& in = writable(slot, a);
        in.base = base;
        for (const Modifier& m : modifiers) {
            put_in(in.by_id, m);
            in.ops[m.op].put(m);
            put_in(in.permanent, m);
        }
        in.calculate();
    }
    dirty(slot, a);
}

// Mob.finalizeSpawn: "followRange = getAttribute(FOLLOW_RANGE); if (!followRange.hasModifier(
// RANDOM_SPAWN_BONUS_ID)) followRange.addPermanentModifier(...)".
void Attributes::give_spawn_bonus(u32 slot) {
    if (!has(slot, attr::kFollowRange)) return;
    touch(slot, attr::kFollowRange);
    if (has_modifier(slot, attr::kFollowRange, attr::kRandomSpawnBonus)) return;
    if (instance(slot, attr::kFollowRange))  // (somebody set its base first: the modifier, beside that)
        add_modifier(slot, attr::kFollowRange, bonus_modifier(slot), true);
    else
        head_[slot].implicit_bonus = 1;
}

// ---------------------------------------------------------------------------- kept
//
// u8 flags (1: the spawn bonus), VarLong the instances that exist, VarInt n, then n instances that
// are not their supplier's: u8 attribute, f64 base, VarInt k, k x (id, f64 amount, u8 operation) -
// the permanent modifiers, in their order. Whoever holds these bytes says which layout they are
// (a chunk's entities, a player's file: their version bytes).

void Attributes::save(u32 slot, base::ByteBuf& out) const {
    const Head none{};
    const Head& h = slot < head_.size() ? head_[slot] : none;
    static const std::vector<Instance> kNoInstances;
    const std::vector<Instance>& instances = h.own ? own_[h.own - 1].instances : kNoInstances;
    const auto said = [&](const Instance& in) {
        return !in.permanent.empty() || !same_bits(in.base, attr::kBase[h.supplier][in.attribute]);
    };
    u8* p = out.reserve(1 + proto::kVarLongMaxBytes + proto::kVarIntMaxBytes);
    p = proto::put_u8(p, h.implicit_bonus ? kSavedBonus : 0);
    p = proto::put_varlong(p, h.touched);
    out.commit(proto::put_varint(p, static_cast<u32>(std::count_if(instances.begin(), instances.end(), said))));
    for (const Instance& in : instances) {
        if (!said(in)) continue;
        p = out.reserve(1 + 8 + proto::kVarIntMaxBytes);
        p = proto::put_u8(p, in.attribute);
        p = proto::put_f64(p, in.base);
        out.commit(proto::put_varint(p, static_cast<u32>(in.permanent.size())));
        for (const Modifier& m : in.permanent) {
            p = out.reserve(proto::str_bound(m.id()) + 8 + 1);
            p = proto::put_str(p, m.id());
            p = proto::put_f64(p, m.amount);
            out.commit(proto::put_u8(p, m.op));
        }
    }
}

namespace {
struct Loaded {
    struct One {
        u8 attribute;
        double base;
        std::vector<Modifier> modifiers;
    };
    u64 touched = 0;
    bool bonus = false;
    std::vector<One> said;
};

bool read_saved(proto::Reader& r, Loaded& out) {
    const u8 flags = r.u8v();
    if (!read_varlong(r, out.touched) || (flags & ~kSavedBonus) || (out.touched >> attr::kCount)) return r.ok = false;
    out.bonus = (flags & kSavedBonus) != 0;
    const u32 n = r.varint();
    if (!r.ok || n > attr::kCount) return r.ok = false;
    out.said.resize(n);
    u64 named = 0;
    for (Loaded::One& in : out.said) {
        in.attribute = r.u8v();
        in.base = r.f64();
        const u32 k = r.varint();
        if (!r.ok || in.attribute >= attr::kCount || !((out.touched >> in.attribute) & 1) || ((named >> in.attribute) & 1) ||
            k > kSavedModifiers)
            return r.ok = false;
        named |= 1ull << in.attribute;
        for (u32 i = 0; i < k; ++i) {
            const std::string_view id = r.str(32767);
            const double amount = r.f64();
            const u8 op = r.u8v();
            proto::Identifier parts;
            if (!r.ok || op >= attr::kOperations || !proto::parse_identifier(id, parts) || parts.size() != id.size())
                return r.ok = false;
            // (One of the game's own ids is as good by its name: only the statics are compared as objects.)
            in.modifiers.push_back(make_modifier(id, amount, op));
        }
    }
    return true;
}
}  // namespace

bool Attributes::readable(std::span<const u8> bytes) {
    proto::Reader r(bytes);
    Loaded loaded;
    return read_saved(r, loaded) && r.done();
}

bool Attributes::now(std::span<const u8> bytes, const world::older::Numbers& old, base::ByteBuf& out) {
    constexpr auto kAttribute = world::older::Kind::kAttribute;
    if (bytes.empty() || old.same(kAttribute)) return false;
    proto::Reader r(bytes);
    const u8 flags = r.u8v();
    u64 was = 0, touched = 0;
    if (!read_varlong(r, was)) return false;
    for (; was != 0; was &= was - 1)
        if (const u32 a = old.now(kAttribute, static_cast<u32>(std::countr_zero(was))); a < attr::kCount) touched |= u64{1} << a;
    const u32 n = r.varint();
    struct One {
        u32 attribute;
        std::span<const u8> rest;  // its base and its modifiers
    };
    std::vector<One> said;
    for (u32 i = 0; i < n && r.ok; ++i) {
        const u32 a = old.now(kAttribute, r.u8v());
        const u8* const from = r.p;
        r.f64();
        for (u32 k = r.varint(); k != 0 && r.ok; --k) r.str(32767), r.f64(), r.u8v();
        if (r.ok && a < attr::kCount) said.push_back({a, {from, r.p}});  // (one that is there no more: without it)
    }
    if (!r.done()) return false;
    u8* p = out.reserve(1 + proto::kVarLongMaxBytes + proto::kVarIntMaxBytes);
    p = proto::put_varlong(proto::put_u8(p, flags), touched);
    out.commit(proto::put_varint(p, static_cast<u32>(said.size())));
    for (const One& one : said) {
        out.commit(proto::put_u8(out.reserve(1), static_cast<u8>(one.attribute)));
        out.append(one.rest.data(), one.rest.size());
    }
    return true;
}

bool Attributes::load(u32 slot, proto::Reader& r) {
    Loaded loaded;
    if (!read_saved(r, loaded)) return false;
    if (!living(slot)) return true;  // (nothing of it is this entity's: it has no attributes)
    Head& h = head_[slot];
    const u64 mine = loaded.touched & attr::kHas[h.supplier];
    // AttributeMap.apply: every instance the tag names - which is every one that existed.
    for (u32 a = 0; a < attr::kCount; ++a) {
        if (!((mine >> a) & 1)) continue;
        const auto it =
            std::find_if(loaded.said.begin(), loaded.said.end(), [&](const Loaded::One& in) { return in.attribute == a; });
        if (it != loaded.said.end())
            apply(slot, a, it->base, it->modifiers);
        else
            apply(slot, a, attr::kBase[h.supplier][a], {});
    }
    if (loaded.bonus && ((mine >> attr::kFollowRange) & 1) && !instance(slot, attr::kFollowRange)) h.implicit_bonus = 1;
    return true;
}

}  // namespace entity
