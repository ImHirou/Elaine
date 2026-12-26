// SPDX-License-Identifier: GPL-3.0-or-later
// com.mojang.serialization.Dynamic over a Tree: what the steps of an upgrade ask of a tag and do to it. Each does nothing with a
// tag that is not of the kind it is for, as Dynamic does.
#pragma once

#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "nbt/tree.hpp"

namespace nbt::upgrade {

using sv = std::string_view;

// -------------------------------------------------------------------- making

Tree text(sv mutf8);  // (of more than a tag may hold: empty)
Tree of_byte(i8 v);
Tree of_int(i32 v);
Tree of_long(i64 v);
Tree of_float(float v);
Tree of_double(double v);
inline Tree of_bool(bool v) { return of_byte(v ? 1 : 0); }
Tree of_ints(std::initializer_list<i32> v);  // an array of ints
inline Tree map() { return Tree::empty(kCompound); }
inline Tree list() { return Tree::empty(kList); }
void push(Tree& list, Tree value);
Tree copy(const Tree& t);

// -------------------------------------------------------------------- asking

inline Tree* get(const Tree& t, sv name) { return t.type() == kCompound ? t.get(name) : nullptr; }
inline bool is_text(const Tree* t) { return t && t->type() == kString; }
inline bool is_number(const Tree* t) { return t && t->numeric(); }
// (A string's bytes may lie in the tag: what is read here is gone when that tag is moved or changed.)
inline sv text_or(const Tree* t, sv other = {}) { return is_text(t) ? t->str() : other; }
// asInt and its like: Number.intValue() of what is a number.
inline i32 int_or(const Tree* t, i32 other) { return is_number(t) ? number::as_int(t->type(), t->number_bytes()) : other; }
inline i64 long_or(const Tree* t, i64 other) { return is_number(t) ? number::as_long(t->type(), t->number_bytes()) : other; }
inline float float_or(const Tree* t, float other) {
    return is_number(t) ? number::as_float(t->type(), t->number_bytes()) : other;
}
inline double double_or(const Tree* t, double other) {
    return is_number(t) ? number::as_double(t->type(), t->number_bytes()) : other;
}
inline bool bool_or(const Tree* t, bool other) { return is_number(t) ? double_or(t, 0) != 0 : other; }  // NbtOps.getBooleanValue
inline bool is_empty_map(const Tree& t) { return t.type() == kCompound && t.size() == 0; }
inline bool is_empty_list(const Tree& t) { return t.type() == kList && t.size() == 0; }
// The elements of a list, to be changed where they lie; none of anything else. (Dynamic takes an array for a list as well. No
// version wrote one where a step asks for a list of anything but numbers; those are asked by numbers_of.)
inline std::span<Tree> elements(Tree& t) { return t.type() == kList && t.items() ? t.own_items().all() : std::span<Tree>(); }
inline std::span<Tree> elements(Tree* t) { return t ? elements(*t) : std::span<Tree>(); }
// The ints of an array or a list of numbers (asIntStream), if they are four.
bool four_ints(const Tree* t, i32 (&out)[4]);
bool same(const Tree& a, const Tree& b);  // Tag.equals

// NamespacedSchema.ensureNamespaced: "stone" is "minecraft:stone"; what is no identifier is what it was.
bool lacks_namespace(sv id);
std::string namespaced(sv id);

// -------------------------------------------------------------------- changing

void set(Tree& t, sv name, Tree value);
Tree take(Tree& t, sv name);  // it is gone from there; no tag if it was not
inline void drop(Tree& t, sv name) { take(t, name); }
// Dynamic.renameField, renameAndFixField: what stood under the new name goes only if there is something under the old one.
template <class Fix>
void rename(Tree& t, sv from, sv to, Fix&& fix) {
    Tree value = take(t, from);
    if (!value) return;
    fix(value);
    if (value) set(t, to, std::move(value));
}
inline void rename(Tree& t, sv from, sv to) {
    rename(t, from, to, [](Tree&) {});
}

}  // namespace nbt::upgrade
