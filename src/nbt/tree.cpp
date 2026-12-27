// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/tree.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <new>

namespace nbt {

namespace {

void* block(void* had, usize bytes) {
    void* const p = std::realloc(had, bytes);
    if (UNLIKELY(!p)) std::abort();
    return p;
}

constexpr usize kArrayHead = 4;  // an array lies as its payload does: how many, and they

}  // namespace

// ---------------------------------------------------------------------------- a tag

Tree::Tree(Tag tag, usize& weighs) {
    switch (tag.type) {
        case kEnd: return;
        case kString:
            weighs += 2 + tag.str().size();
            *this = string(tag.str());
            return;
        case kByteArray:
        case kIntArray:
        case kLongArray: {
            const std::span<const u8> bytes = tag.bytes();
            weighs += bytes.size();
            void* const p = block(nullptr, bytes.size());
            std::memcpy(p, bytes.data(), bytes.size());
            set_far(p);
            break;
        }
        case kList: {
            weighs += 5;
            if (tag.size() == 0) break;
            Items* const list = new Items;
            set_far(list);
            Tree* to = list->open(0, tag.size());
            for (const Tag e : tag.elements()) {
                *to++ = Tree(e, weighs);
                weighs += kWrap;
            }
            break;
        }
        case kCompound: {
            weighs += 1;
            if (tag.size() == 0) break;
            Fields* const all = new Fields;
            set_far(all);
            for (const Tag e : tag.entries()) {
                usize its = 0;
                Tree value(e, its);
                if (const u32 had = all->find(e.name()); UNLIKELY(had != Fields::kNone)) {
                    weighs -= all->at[had].value.weight();
                    all->at[had].value = std::move(value);
                } else {
                    weighs += of_name(e.name());
                    all->add(e.name(), std::move(value));
                }
                weighs += its;
            }
            break;
        }
        default:
            weighs += kFixedSize[tag.type];
            std::memcpy(b_ + 8, tag.payload(), kFixedSize[tag.type]);
            break;
    }
    b_[0] = tag.type;  // (last: nothing of a tag that is half made is let go of)
}

Tree Tree::empty(Type type) {
    Tree t;
    t.b_[0] = type;
    return t;
}

Tree Tree::number(Type type, const u8* payload) {
    Tree t;
    t.b_[0] = type;
    std::memcpy(t.b_ + 8, payload, kFixedSize[type]);
    return t;
}

Tree Tree::string(std::string_view s) {
    DCHECK(s.size() <= kMaxStringBytes);
    Tree t;
    if (s.size() <= kNear) {
        t.b_[1] = static_cast<u8>(s.size());
        copy_bytes(t.b_ + 2, s.data(), s.size());
    } else {
        u8* const p = static_cast<u8*>(block(nullptr, sizeof(u32) + s.size()));
        store_le<u32>(p, static_cast<u32>(s.size()));
        std::memcpy(p + sizeof(u32), s.data(), s.size());
        t.b_[1] = kFar;
        t.set_far(p);
    }
    t.b_[0] = kString;
    return t;
}

Tree Tree::array(Type type, u32 count) {
    Tree t;
    const usize bytes = kArrayHead + usize{count} * (type == kByteArray ? 1 : type == kIntArray ? 4 : 8);
    u8* const p = static_cast<u8*>(block(nullptr, bytes));
    std::memset(p, 0, bytes);
    store_be32(p, count);
    t.b_[0] = type;
    t.set_far(p);
    return t;
}

void Tree::drop_far() {
    void* const p = far();
    switch (type()) {
        case kString:
            if (b_[1] == kFar) std::free(p);
            break;
        case kList: delete static_cast<Items*>(p); break;
        case kCompound: delete static_cast<Fields*>(p); break;
        default: std::free(p); break;
    }
    b_[0] = kEnd;
}

std::string_view Tree::str() const {
    DCHECK(type() == kString);
    if (b_[1] != kFar) return {reinterpret_cast<const char*>(b_) + 2, b_[1]};
    const char* const p = static_cast<const char*>(far());
    return {p + sizeof(u32), load_le<u32>(p)};
}

u32 Tree::size() const {
    if (type() == kCompound) return fields() ? fields()->live : 0;
    if (type() == kList) return items() ? items()->size : 0;
    return load_be32(far());
}

u8* Tree::numbers() const { return static_cast<u8*>(far()) + kArrayHead; }

Tree::Items& Tree::own_items() {
    if (!far()) set_far(new Items);
    return *static_cast<Items*>(far());
}

Tree::Fields& Tree::own_fields() {
    if (!far()) set_far(new Fields);
    return *static_cast<Fields*>(far());
}

Tree* Tree::get(std::string_view name) const {
    const Fields* const all = fields();
    if (!all) return nullptr;
    const u32 i = all->find(name);
    return i != Fields::kNone ? &all->at[i].value : nullptr;
}

usize Tree::weight() const {
    switch (type()) {
        case kEnd: return 0;
        case kString: return 2 + str().size();
        case kByteArray:
        case kIntArray:
        case kLongArray: return kArrayHead + usize{size()} * kFixedSize[element_type()];
        case kList: {
            usize n = 5;
            if (items())
                for (const Tree& e : items()->all()) n += kWrap + e.weight();
            return n;
        }
        case kCompound: {
            usize n = 1;
            if (fields())
                for (const Entry& e : fields()->all())
                    if (e.value) n += of_name(e.name()) + e.value.weight();
            return n;
        }
        default: return kFixedSize[type()];
    }
}

namespace {

struct Written {
    base::ByteBuf& out;
    usize end;       // no longer than up to here
    u32 array_most;  // so many numbers of an array

    bool put(const Tree& t) const {
        Writer w(out);
        switch (t.type()) {
            case kEnd: return true;
            case kString: w.put_string_raw(t.str()); break;
            case kByteArray:
            case kIntArray:
            case kLongArray: {
                const u32 n = std::min(t.size(), array_most);
                w.put_int(static_cast<i32>(n));
                w.put_raw({t.numbers(), usize{n} * kFixedSize[t.element_type()]});
                break;
            }
            case kList: {
                const std::span<const Tree> all = t.items() ? t.items()->all() : std::span<Tree>();
                Type of = all.empty() ? kEnd : all[0].type();
                for (const Tree& e : all)
                    if (e.type() != of) {
                        of = kCompound;
                        break;
                    }
                w.begin_list(of, static_cast<u32>(all.size()));
                for (const Tree& e : all) {
                    // (A wrapper to who reads it is a compound of one entry, "".)
                    const bool wrap = of == kCompound && (e.type() != kCompound || (e.size() == 1 && e.get({}) != nullptr));
                    if (wrap) w.entry(e.type(), {});
                    if (!put(e)) return false;
                    if (wrap) w.end_compound();
                }
                break;
            }
            case kCompound:
                if (t.fields())
                    for (const Tree::Entry& e : t.fields()->all()) {
                        if (!e.value) continue;
                        w.entry(e.value.type(), e.name());
                        if (!put(e.value)) return false;
                    }
                w.end_compound();
                break;
            default: w.put_raw({t.number_bytes(), kFixedSize[t.type()]}); break;
        }
        return LIKELY(out.len <= end);
    }
};

}  // namespace

void Tree::write(base::ByteBuf& out) const { Written{out, ~usize{0}, ~0u}.put(*this); }
namespace {
// Where so many bytes more end: `most` may be all there is.
usize end_of(const base::ByteBuf& out, usize most) { return most > ~usize{0} - out.len ? ~usize{0} : out.len + most; }
}  // namespace
bool Tree::write(base::ByteBuf& out, usize most) const { return Written{out, end_of(out, most), ~0u}.put(*this); }

bool Tree::write_shown(base::ByteBuf& out, usize most) const { return Written{out, end_of(out, most), 129}.put(*this); }

// ---------------------------------------------------------------------------- a list's row

Tree::Items::~Items() {
    for (Tree& t : all()) t.drop();
    std::free(at);
}

Tree* Tree::Items::open(u32 where, u32 n) {
    if (size + n > cap) {
        cap = std::max({size + n, cap + cap / 2, 4u});
        at = static_cast<Tree*>(block(static_cast<void*>(at), usize{cap} * sizeof(Tree)));
    }
    std::memmove(static_cast<void*>(at + where + n), static_cast<const void*>(at + where), usize{size - where} * sizeof(Tree));
    std::memset(static_cast<void*>(at + where), 0, usize{n} * sizeof(Tree));
    size += n;
    return at + where;
}

void Tree::Items::take(u32 where, u32 n, std::vector<Tree>* into) {
    for (u32 i = where; i < where + n; ++i) {
        if (into)
            into->push_back(std::move(at[i]));
        else
            at[i].drop();
    }
    std::memmove(static_cast<void*>(at + where), static_cast<const void*>(at + where + n),
                 usize{size - where - n} * sizeof(Tree));
    size -= n;
}

// ---------------------------------------------------------------------------- a compound's row

namespace {

void name_entry(Tree::Entry& e, u32 hash, std::string_view name) {
    store_le<u32>(e.name_, hash);
    store_le<u16>(e.name_ + 4, static_cast<u16>(name.size()));
    if (name.size() <= Tree::Entry::kNear) {
        copy_bytes(e.name_ + 6, name.data(), name.size());
        return;
    }
    void* const p = block(nullptr, name.size());
    std::memcpy(p, name.data(), name.size());
    std::memcpy(e.name_ + 8, &p, sizeof p);
}

void unname(Tree::Entry& e) {
    if (load_le<u16>(e.name_ + 4) > Tree::Entry::kNear) {
        void* p;
        std::memcpy(&p, e.name_ + 8, sizeof p);
        std::free(p);
    }
    store_le<u16>(e.name_ + 4, u16{0});
}

}  // namespace

Tree::Fields::~Fields() {
    for (Entry& e : all()) {
        unname(e);
        e.value.drop();
    }
    std::free(at);
    std::free(table);
}

u32 Tree::Fields::hash_of(std::string_view name) {
    constexpr u64 kMix = 0x9E3779B97F4A7C15ull;
    u64 h = name.size() * kMix;
    const char* p = name.data();
    usize n = name.size();
    for (; n >= 8; n -= 8, p += 8) {
        h = (h ^ load_le<u64>(p)) * kMix;
        h ^= h >> 29;
    }
    u64 last = 0;
    if (n != 0) std::memcpy(&last, p, n);
    h = (h ^ last) * kMix;
    return static_cast<u32>(h ^ h >> 32);
}

u32 Tree::Fields::find(std::string_view name) const {
    const u32 h = hash_of(name);
    const auto is = [&](u32 i) { return at[i].hash() == h && at[i].value && at[i].name() == name; };
    if (!table) {
        for (u32 i = 0; i < size; ++i)
            if (is(i)) return i;
        return kNone;
    }
    for (u32 k = h & mask; table[k] != kNone; k = (k + 1) & mask)
        if (table[k] < size && is(table[k])) return table[k];
    return kNone;
}

void Tree::Fields::index() {
    const u32 n = std::bit_ceil((live + 1) * 2);
    table = static_cast<u32*>(block(table, usize{n} * sizeof(u32)));
    std::fill_n(table, n, kNone);
    mask = n - 1;
    used = 0;
    for (u32 i = 0; i < size; ++i) {
        if (!at[i].value) continue;
        u32 k = at[i].hash() & mask;
        while (table[k] != kNone) k = (k + 1) & mask;
        table[k] = i;
        ++used;
    }
}

u32 Tree::Fields::add(std::string_view name, Tree&& value) {
    if (size == cap) {
        cap = std::max(cap * 2, 4u);
        at = static_cast<Entry*>(block(static_cast<void*>(at), usize{cap} * sizeof(Entry)));
    }
    const u32 h = hash_of(name), i = size++;
    Entry* const e = new (at + i) Entry;
    name_entry(*e, h, name);
    e->value = std::move(value);
    ++live;
    if (table && (used + 1) * 4 <= (mask + 1) * 3) {
        u32 k = h & mask;
        while (table[k] != kNone) k = (k + 1) & mask;
        table[k] = i;
        ++used;
    } else if (table || size > kFew) {
        index();
    }
    return i;
}

void Tree::Fields::pop() {
    unname(at[size - 1]);
    at[size - 1].value.drop();
    --size, --live;  // (the table may go on naming its place: whoever is there next is asked for his name)
}

Tree Tree::Fields::take(u32 where) {
    Tree value = std::move(at[where].value);
    unname(at[where]);
    --live;
    if (size - live <= live + 8) return value;
    u32 n = 0;
    for (u32 i = 0; i < size; ++i) {
        if (!at[i].value) continue;
        if (n != i) std::memcpy(static_cast<void*>(at + n), static_cast<const void*>(at + i), sizeof(Entry));
        ++n;
    }
    size = n;
    if (live > kFew) {
        index();
    } else {
        std::free(table);
        table = nullptr;
    }
    return value;
}

// ---------------------------------------------------------------------------- comparing

bool equal(Tag a, const Tree& b) {
    if (a.type != b.type()) return false;
    switch (a.type) {
        case kEnd: return true;
        case kString: return a.str() == b.str();
        case kByteArray:
        case kIntArray:
        case kLongArray: {
            const std::span<const u8> bytes = a.bytes();
            return a.size() == b.size() && std::memcmp(bytes.data() + kArrayHead, b.numbers(), bytes.size() - kArrayHead) == 0;
        }
        case kList: {
            if (a.size() != b.size()) return false;
            if (a.size() == 0) return true;
            const Tree* other = b.items()->at;
            for (const Tag e : a.elements())
                if (!equal(e, *other++)) return false;
            return true;
        }
        case kCompound: {
            const ByName mine(a);
            if (mine.count() != b.size()) return false;
            for (const Tag e : a.entries()) {
                if (!mine.kept(e)) continue;  // shadowed by a later entry of the same name
                const Tree* const other = b.get(e.name());
                if (!other || !equal(e, *other)) return false;
            }
            return true;
        }
        default: {  // (Float.equals: NaN is NaN, and nought is not nought below nought)
            if (std::memcmp(a.payload(), b.number_bytes(), kFixedSize[a.type]) == 0) return true;
            if (a.type != kFloat && a.type != kDouble) return false;
            const double x = a.as_double(), y = b.as_double();
            return x != x && y != y;
        }
    }
}

bool matches(Tag expected, const Tree& actual, bool partial_lists, u64* left) {
    if (!expected) return true;
    if (spent(left, expected.type == kCompound ? 1 + expected.size() : 1)) return false;
    if (expected.type != actual.type()) return false;
    if (expected.type == kCompound) {
        const auto has = [&](Tag e) {
            const Tree* const have = actual.get(e.name());
            return have && matches(e, *have, partial_lists, left);
        };
        if (LIKELY(expected.size() == 1)) return has(*expected.entries().begin());  // (as a list of thousands is asked)
        const ByName asked(expected);
        for (const Tag e : expected.entries())
            if (asked.kept(e) && !has(e)) return false;
        return true;
    }
    if (expected.type == kList && partial_lists) {
        if (expected.size() == 0) return actual.size() == 0;
        if (actual.size() < expected.size()) return false;
        for (const Tag asked : expected.elements()) {
            const std::span<const Tree> all = actual.items()->all();
            if (std::none_of(all.begin(), all.end(), [&](const Tree& have) { return matches(asked, have, partial_lists, left); }))
                return false;
        }
        return true;
    }
    return equal(expected, actual);
}

// ---------------------------------------------------------------------------- paths

void look(const Path::Node& node, Tag pattern, const Spot& parent, std::deque<Tree>& loose, std::vector<Spot>& out, u64* left) {
    using Kind = Path::Node;
    Tree& tag = *parent.tag;
    if (spent(left)) return;
    const auto number = [&](u32 i) {
        const Type of = tag.element_type();
        out.push_back({&loose.emplace_back(Tree::number(of, tag.numbers() + usize{i} * kFixedSize[of])), nullptr, kEnd, 0});
    };
    switch (node.kind) {
        case Kind::kChild:
        case Kind::kMatchObject: {
            if (tag.type() != kCompound || !tag.fields()) break;
            Tree::Fields& all = tag.own_fields();
            const u32 at = all.find(node.name);
            if (at == Tree::Fields::kNone) break;
            if (node.kind == Kind::kMatchObject && !matches(pattern, all.at[at].value, true, left)) break;
            out.push_back({&all.at[at].value, &all, kCompound, at});
            break;
        }
        case Kind::kMatchRoot:
            if (tag.type() == kCompound && matches(pattern, tag, true, left)) out.push_back(parent);
            break;
        case Kind::kIndex: {
            if (!tag.collection()) break;
            const i64 size = tag.size(), at = node.index < 0 ? size + node.index : i64{node.index};
            if (at < 0 || at >= size) break;
            const u32 i = static_cast<u32>(at);
            if (tag.type() == kList)
                out.push_back({&tag.own_items().at[i], &tag.own_items(), kList, i});
            else
                number(i);
            break;
        }
        case Kind::kAll:
            if (tag.type() == kList) {
                if (!tag.items()) break;
                Tree::Items& all = tag.own_items();
                for (u32 i = 0; i < all.size && !spent(left); ++i) out.push_back({&all.at[i], &all, kList, i});
            } else if (tag.collection()) {
                for (u32 i = 0; i < tag.size() && !spent(left); ++i) number(i);
            }
            break;
        case Kind::kMatchElement:
            if (tag.type() == kList && tag.items()) {
                Tree::Items& all = tag.own_items();
                for (u32 i = 0; i < all.size; ++i)
                    if (matches(pattern, all.at[i], true, left)) out.push_back({&all.at[i], &all, kList, i});
            }
            break;
    }
}

bool find(const Path& path, const Tree& root, std::vector<Spot>& out, std::deque<Tree>& loose, std::string_view& missing,
          u64* left) {
    // (Nothing is changed by a path that makes nothing.)
    out.assign(1, {const_cast<Tree*>(&root), nullptr, kEnd, 0});
    std::vector<Spot> next;
    for (const Path::Node& node : path.nodes) {
        const Pattern pattern(node);
        next.clear();
        for (const Spot& s : out) look(node, pattern.tag, s, loose, next, left);
        if (next.empty()) {
            missing = std::string_view(path.text).substr(0, node.end);
            out.clear();
            return false;
        }
        out.swap(next);
    }
    return true;
}

}  // namespace nbt
