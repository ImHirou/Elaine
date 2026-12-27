// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/functions.hpp"

#include <algorithm>
#include <span>
#include <type_traits>
#include <utility>

namespace worldgen {

namespace {

// The bytes of numbers, one behind the other: equal where vanilla's records are (Float.compare, Double.compare: a nought with a
// sign is another number. No file has a NaN).
template <class T>
void append(std::string& key, std::span<const T> numbers) {
    static_assert(std::has_unique_object_representations_v<T> || std::is_floating_point_v<T>);
    if (!numbers.empty()) key.append(reinterpret_cast<const char*>(numbers.data()), numbers.size_bytes());
}

constexpr u32 kOpen = ~0u;

}  // namespace

template <class T, class Rows>
u32 Functions::intern(std::string key, T&& value, Rows& rows, std::unordered_map<std::string, u32>& numbers) {
    const auto [at, is_new] = numbers.try_emplace(std::move(key), static_cast<u32>(rows.size()));
    if (is_new) rows.push_back(std::forward<T>(value));
    return at->second;
}

u32 Functions::add(const Function& f) {
    return intern(std::string(reinterpret_cast<const char*>(&f), sizeof f), f, rows_, by_row_);
}
u32 Functions::constant(float v) {
    Function f;
    f.f0 = v;
    return add(f);
}
u32 Functions::reference(u32 entry) {
    Function f;
    f.kind = Function::kReference, f.i0 = static_cast<i32>(entry);
    return add(f);
}
u32 Functions::unary(Function::Unary which, u32 a) {
    Function f;
    f.kind = Function::kUnary, f.which = which, f.a = a;
    return add(f);
}
u32 Functions::binary(Function::Binary which, u32 a, u32 b) {
    Function f;
    f.kind = Function::kBinary, f.which = which, f.a = a, f.b = b;
    return add(f);
}

u32 Functions::add(Curve curve) {
    std::string key;
    append<u32>(key, {{curve.coordinate}});
    for (const Curve::Point& p : curve.points) {
        append<float>(key, {{p.location, p.derivative, p.curve == kNone ? p.value : 0.0f}});
        append<u32>(key, {{p.curve}});
    }
    return intern(std::move(key), std::move(curve), curves_, by_curve_);
}
u32 Functions::add(Choice choice) {
    std::string key;
    append<float>(key, choice.thresholds);
    append<u32>(key, choice.functions);  // (one more of them than of the others: so where these begin is no question)
    return intern(std::move(key), std::move(choice), choices_, by_choice_);
}
u32 Functions::add(const BlendedNoise& n) {
    std::string key;
    append<double>(key, {{n.xz_scale, n.y_scale, n.xz_factor, n.y_factor, n.smear_scale_multiplier}});
    return intern(std::move(key), n, blended_, by_blended_);
}

void Functions::define(u32 entry, u32 function) {
    if (entry >= entries_.size()) entries_.resize(entry + 1, kNone);
    entries_[entry] = function;
}

bool Functions::ends(u32 function, std::string& why) {
    struct Part {
        u32 function;
        u32 within;  // curves, one in the other: whoever goes through a function goes down those by calls as well
    };
    struct Asked {
        u32 function;
        std::vector<Part> parts;
        usize next = 0;
        u32 deepest = 0;
    };
    // (A list of what is still to be done, and no call within a call: how deep it goes is what is asked.)
    std::vector<Asked> open;
    deep_.resize(rows_.size(), 0);
    const auto ask = [&](u32 f) {
        Asked& its = open.emplace_back();
        its.function = f;
        deep_[f] = kOpen;
        if (rows_[f].kind == Function::kSpline && rows_[f].list != kNone)
            each_coordinate(rows_[f].list, [&](u32 part, u32 within) { its.parts.push_back({part, within}); });
        else
            each_part(rows_[f], [&](u32 part) { its.parts.push_back({part, 0}); });
        if (rows_[f].kind == Function::kReference)
            if (const u32 named = defined(static_cast<u32>(rows_[f].i0)); named != kNone) its.parts.push_back({named, 0});
    };
    const auto no = [&](const char* what) {
        for (const Asked& its : open) deep_[its.function] = 0;
        return why = what, false;
    };
    if (deep_[function] != 0) return true;
    ask(function);
    while (!open.empty()) {
        Asked& its = open.back();
        if (its.next == its.parts.size()) {
            const u32 deep = its.deepest + 1;
            if (deep > kMostDeep) return no("It is made of more than a thousand functions one within the other");
            deep_[its.function] = deep;
            open.pop_back();
            continue;  // (whoever asked for it finds it known)
        }
        const auto [part, within] = its.parts[its.next];
        if (deep_[part] == kOpen) return no("It is made of itself");
        if (deep_[part] == 0) {
            ask(part);
            continue;
        }
        its.deepest = std::max(its.deepest, within + deep_[part]);
        ++its.next;
    }
    return true;
}

}  // namespace worldgen
