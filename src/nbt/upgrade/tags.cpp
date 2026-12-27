// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/upgrade/tags.hpp"

#include <bit>
#include <cstring>

namespace nbt::upgrade {

Tree text(sv mutf8) { return Tree::string(mutf8.size() > kMaxStringBytes ? sv() : mutf8); }

Tree of_byte(i8 v) {
    const u8 b = static_cast<u8>(v);
    return Tree::number(kByte, &b);
}

Tree of_int(i32 v) {
    u8 b[4];
    store_be32(b, static_cast<u32>(v));
    return Tree::number(kInt, b);
}

Tree of_long(i64 v) {
    u8 b[8];
    store_be64(b, static_cast<u64>(v));
    return Tree::number(kLong, b);
}

Tree of_float(float v) {
    u8 b[4];
    store_be32(b, std::bit_cast<u32>(v + 0.0f));  // (FloatTag.valueOf: one nought)
    return Tree::number(kFloat, b);
}

Tree of_double(double v) {
    u8 b[8];
    store_be64(b, std::bit_cast<u64>(v + 0.0));
    return Tree::number(kDouble, b);
}

Tree of_ints(std::initializer_list<i32> v) {
    Tree t = Tree::array(kIntArray, static_cast<u32>(v.size()));
    u8* p = t.numbers();
    for (const i32 n : v) store_be32(p, static_cast<u32>(n)), p += 4;
    return t;
}

void push(Tree& list, Tree value) {
    if (list.type() != kList || !value) return;
    Tree::Items& items = list.own_items();
    *items.open(items.size, 1) = std::move(value);
}

Tree copy(const Tree& t) {
    switch (t.type()) {
        case kEnd: return {};
        case kString: return text(t.str());
        case kByteArray:
        case kIntArray:
        case kLongArray: {
            Tree to = Tree::array(t.type(), t.size());
            copy_bytes(to.numbers(), t.numbers(), usize{t.size()} * kFixedSize[t.element_type()]);
            return to;
        }
        case kList: {
            Tree to = list();
            if (t.items())
                for (const Tree& e : t.items()->all()) push(to, copy(e));
            return to;
        }
        case kCompound: {
            Tree to = map();
            if (t.fields())
                for (const Tree::Entry& e : t.fields()->all())
                    if (e.value) to.own_fields().add(e.name(), copy(e.value));
            return to;
        }
        default: return Tree::number(t.type(), t.number_bytes());
    }
}

bool four_ints(const Tree* t, i32 (&out)[4]) {
    if (!t || !t->collection() || t->size() != 4) return false;
    if (t->array()) {
        const Type of = t->element_type();
        for (u32 i = 0; i < 4; ++i) out[i] = number::as_int(of, t->numbers() + usize{i} * kFixedSize[of]);
        return true;
    }
    for (u32 i = 0; i < 4; ++i) {
        const Tree& e = t->items()->at[i];
        if (!e.numeric()) return false;
        out[i] = int_or(&e, 0);
    }
    return true;
}

bool same(const Tree& a, const Tree& b) {
    if (a.type() != b.type()) return false;
    if (a.type() == kEnd) return true;
    base::ByteBuf bytes;
    Writer(bytes).root(a.type());
    a.write(bytes);
    Doc doc;
    return doc.parse({bytes.data, bytes.len}, Form::kNameless, kTrusted) == Error::kNone && equal(doc.root(), b);
}

namespace {

bool path_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' || c == '/';
}

bool is_path(sv s) {
    for (const char c : s)
        if (!path_char(c)) return false;
    return true;
}

}  // namespace

bool lacks_namespace(sv id) {
    const usize colon = id.find(':');
    return colon == sv::npos ? is_path(id) : colon == 0 && is_path(id.substr(1));
}

std::string namespaced(sv id) {
    std::string s;
    if (lacks_namespace(id)) {
        s = "minecraft:";
        if (!id.empty() && id[0] == ':') id.remove_prefix(1);
    }
    return s.append(id);
}

void set(Tree& t, sv name, Tree value) {
    if (t.type() != kCompound || !value) return;
    if (Tree* const had = t.get(name))
        *had = std::move(value);
    else
        t.own_fields().add(name, std::move(value));
}

Tree take(Tree& t, sv name) {
    if (t.type() != kCompound || !t.fields()) return {};
    Tree::Fields& all = t.own_fields();
    const u32 i = all.find(name);
    return i == Tree::Fields::kNone ? Tree() : all.take(i);
}

void put_back(Tree& t) {
    if (Tree was = take(t, kAside); was && !was.numeric()) t = std::move(was);
    if (t.type() == kCompound && t.fields()) {
        for (Tree::Entry& e : t.own_fields().all())
            if (e.value) put_back(e.value);
    } else {
        for (Tree& e : elements(t)) put_back(e);
    }
}

}  // namespace nbt::upgrade
