// SPDX-License-Identifier: GPL-3.0-or-later
// Numbers that a loot table, a condition or `/compute` works out (server/items/loot_context.hpp). From the 26.3 jar, each case by
// its class:
//   providers.number.ints.* (ContextIntProviderTypes) and providers.number.floats.* (ContextFloatProviderTypes);
//   AggregateProvider, BinaryProvider, UnaryProvider, RangeProvider, PowerProvider, ConditionalProvider, DispatcherProvider,
//   DistributionProvider, StoredNumberAccess; score.ScoreboardNameProviders; IntRangePredicate, FloatRangePredicate;
//   LevelBasedValue.
// Of java.lang.Math - absExact, negateExact, subtractExact, floorDivExact, powExact - the bytecode of the JDK 26.3 runs on (25).
//
// What throws in vanilla (ArithmeticException) is false here, and what it says is kept for who shows it: `/compute` does, and to
// everybody else such a number is nought ("getInt", "getFloat").
#include <algorithm>
#include <bit>
#include <cmath>

#include "base/java_number.hpp"
#include "nbt/snbt.hpp"
#include "phys/mth.hpp"
#include "proto/entity_codec.hpp"
#include "server/commands/command.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot_context.hpp"
#include "server/packs/environment.hpp"

#include PROTO_GEN_BIOMES_HPP

namespace server {

i32 LootContext::next_between(i32 lo, i32 hi) {
    // "min >= max ? min : random.nextInt(max - min + 1) + min": a width that is no positive int throws, and the command that
    // asked ends in an unexpected error. Here nothing more is made of it (`spent`).
    if (lo >= hi) return lo;
    const i64 width = static_cast<i64>(hi) - lo + 1;
    if (width > INT32_MAX) return stop(), lo;
    return next_int(static_cast<i32>(width)) + lo;
}

namespace {

constexpr i64 kMostRounds =
    65536;  // of a binomial that says itself how many: BinomialDistributionGenerator draws once for each of `n`

std::string not_here(std::string what) { return what + " is not read by this server yet"; }

struct Name {
    std::string_view name;
    LootNumber::Kind kind;
    enum Of : u8 { kBoth, kInts, kFloats } of = kBoth;
    enum Shape : u8 { kSelf, kOne, kTwo, kMany, kPower } shape = kSelf;
};
using N = LootNumber;
constexpr Name kNames[] = {
    {"abs", N::kAbs, Name::kBoth, Name::kOne},
    {"avg", N::kAvg, Name::kBoth, Name::kMany},
    {"binomial", N::kBinomial, Name::kInts},
    {"ceil", N::kCeil, Name::kFloats, Name::kOne},
    {"conditional", N::kConditional},
    {"constant", N::kConstant},
    {"cos", N::kCos, Name::kFloats, Name::kOne},
    {"sub", N::kSub, Name::kBoth, Name::kTwo},
    {"enchantment_level", N::kEnchantmentLevel, Name::kFloats},
    {"environment_attribute", N::kEnvironmentAttribute},
    {"floor", N::kFloor, Name::kFloats, Name::kOne},
    {"from_float", N::kConvert, Name::kInts},
    {"from_int", N::kConvert, Name::kFloats},
    {"length", N::kLength, Name::kFloats, Name::kMany},
    {"max", N::kMax, Name::kBoth, Name::kMany},
    {"min", N::kMin, Name::kBoth, Name::kMany},
    {"floor_mod", N::kFloorMod, Name::kInts, Name::kTwo},
    {"floor_div", N::kFloorDiv, Name::kInts, Name::kTwo},
    {"mod", N::kMod, Name::kBoth, Name::kTwo},
    {"div", N::kDiv, Name::kBoth, Name::kTwo},
    {"negate", N::kNegate, Name::kBoth, Name::kOne},
    {"number_dispatcher", N::kDispatcher},
    {"pow", N::kPow, Name::kBoth, Name::kPower},
    {"mul", N::kMul, Name::kBoth, Name::kMany},
    {"round", N::kRound, Name::kFloats, Name::kOne},
    {"score", N::kScore, Name::kInts},
    {"sin", N::kSin, Name::kFloats, Name::kOne},
    {"sqrt", N::kSqrt, Name::kFloats, Name::kOne},
    {"storage", N::kStorage},
    {"add", N::kAdd, Name::kBoth, Name::kMany},
    {"truncate", N::kTruncate, Name::kFloats, Name::kOne},
    {"uniform", N::kUniform},
    {"weighted_list", N::kWeighted},
};

LootNumber nought(bool whole) {
    LootNumber n;
    n.whole = whole;
    return n;
}

// One that is worked on by more than draws: nobody says beforehand what it may come to.
bool unbounded(LootNumber& n) {
    n.bounded = false;
    return true;
}

// ScoreboardNameProviders.CODEC: whose score - the name of a LootContext.EntityTarget, or one that says its type.
bool read_score_holder(LootReading& r, nbt::Tag tag, LootNumber& out) {
    if (!tag) return r.missing("target");
    if (tag.type == nbt::kString) {
        out.of_target = true;
        return read_target(r, tag, out.target);
    }
    if (tag.type != nbt::kCompound) return r.no("Not a score holder");
    const std::string type = loot_name(tag.get("type"));
    if (type == "minecraft:fixed") return read_string(r, tag, "name", out.holder);
    if (type != "minecraft:context") return r.no("Unknown type of score holder '" + type + "'");
    out.of_target = true;
    return tag.get("target") ? read_target(r, tag.get("target"), out.target) : r.missing("target");
}

bool fields_of(LootReading& r, nbt::Tag tag, const Name& as, bool whole, LootNumber& out) {
    const auto term = [&](std::string_view key, bool ints, bool optional = false) {
        const nbt::Tag of = tag.get(key);
        LootNumber& t = out.terms.emplace_back(nought(ints));
        return of ? read_number(r, of, ints, t) : optional || r.missing(key);
    };
    const auto condition = [&](nbt::Tag in) {
        const nbt::Tag of = in.get("condition");
        return of ? read_condition(r, of, out.conditions.emplace_back()) : r.missing("condition");
    };
    switch (as.shape) {
        case Name::kOne: return term("input", whole) && unbounded(out);
        case Name::kTwo: return term("left", whole) && term("right", whole) && unbounded(out);
        case Name::kPower: return term("base", whole) && term("exponent", whole) && unbounded(out);
        case Name::kMany: {
            const nbt::Tag inputs = tag.get("inputs");
            if (!inputs) return r.missing("inputs");
            const bool ok = each_of_set(r, inputs, whole ? LootRegistry::kInt : LootRegistry::kFloat, [&](nbt::Tag t) {
                return read_number(r, t, whole, out.terms.emplace_back(nought(whole)));
            });
            return ok && unbounded(out);
        }
        default: break;
    }
    switch (as.kind) {
        case N::kConstant: {
            const nbt::Tag value = tag.get("value");
            if (!value.numeric()) return r.missing("value");
            out.value = whole ? value.as_int() : 0;
            out.part = whole ? 0.0f : value.as_float();
            out.least = out.most = out.value;
            return true;
        }
        case N::kUniform: {
            if (!term("min", whole) || !term("max", whole)) return false;
            out.bounded = whole && out.terms[0].bounded && out.terms[1].bounded;
            if (!out.bounded) return true;
            out.least = out.terms[0].least, out.most = std::max(out.terms[0].most, out.terms[1].most);
            // ("nextInt(max - min + 1)" throws where that is no positive int, and the command ends in an unexpected error.)
            if (out.most - out.least >= INT32_MAX) return r.no("Too wide a range for a number");
            return true;
        }
        case N::kBinomial: {
            if (!term("n", true) || !term("p", false)) return false;
            if (!out.terms[0].bounded) return unbounded(out);
            out.least = 0, out.most = std::max<i64>(out.terms[0].most, 0);
            return out.most <= kMostRounds || r.no(not_here("A binomial number of more than 65536 rounds"));
        }
        case N::kConditional: return condition(tag) && term("on_true", whole) && term("on_false", whole, true) && unbounded(out);
        case N::kConvert: return term("input", !whole) && unbounded(out);
        case N::kDispatcher: {
            const nbt::Tag cases = tag.get("cases");
            if (!cases.collection()) return r.missing("cases");
            for (const nbt::Tag c : cases.elements()) {
                if (c.type != nbt::kCompound) return r.no("Not a case of a number");
                const nbt::Tag value = c.get("value");
                if (!condition(c)) return false;
                if (!value) return r.missing("value");
                if (!read_number(r, value, whole, out.terms.emplace_back(nought(whole)))) return false;
            }
            return term("default", whole, true) && unbounded(out);
        }
        case N::kScore:
            return read_score_holder(r, tag.get("target"), out) && read_string(r, tag, "score", out.name) &&
                   term("fallback", true, true) && unbounded(out);
        case N::kStorage: {
            out.name = loot_name(tag.get("storage"));
            if (out.name.empty()) return r.missing("storage");
            std::string path;
            if (!read_string(r, tag, "path", path)) return false;
            u32 cursor = 0;
            cmd::Error wrong;
            if (!cmd::parse_nbt_path(path, cursor, out.path, wrong)) return r.no("Not a path of NBT: " + path);
            return term("fallback", whole, true) && unbounded(out);
        }
        case N::kWeighted: {  // WeightedList.nonEmptyCodec: a list of {data, weight}
            const nbt::Tag all = tag.get("distribution");
            if (!all.collection()) return r.missing("distribution");
            i64 total = 0;
            for (const nbt::Tag e : all.elements()) {
                if (e.type != nbt::kCompound) return r.no("Not a weighted number");
                const nbt::Tag data = e.get("data"), weight = e.get("weight");
                if (!data || !weight) return r.missing(data ? "weight" : "data");
                if (!weight.numeric() || weight.as_int() < 0) return r.no("Value must be non-negative: weight");
                if (!read_number(r, data, whole, out.terms.emplace_back(nought(whole)))) return false;
                out.weights.push_back(weight.as_int());
                total += weight.as_int();
            }
            if (total == 0) return r.no("Weighted list must contain at least one entry with non-zero weight");
            if (total > INT32_MAX) return r.no("Sum of weights must be <= 2147483647");
            return unbounded(out);
        }
        case N::kEnchantmentLevel: {
            // "level = context.getOptional(ENCHANTMENT_LEVEL)": the enchantments' own contexts have one, and no other.
            out.of_level = true;
            return read_level_value(r, tag, "amount", out.by_level.emplace_back());
        }
        case N::kEnvironmentAttribute: {
            // EnvironmentAttributeValue, of ints and of floats: "attribute.type().toInt() != null". (No attribute is an int.)
            const std::string name = loot_name(tag.get("attribute"));
            if (name.empty()) return r.missing("attribute");
            const u32 its = packs::attribute_named(name);
            if (its == ~0u)
                return r.no("Unknown registry key in ResourceKey[minecraft:root / minecraft:environment_attribute]: " + name);
            using Kind = proto::gen::environment::Kind;
            const Kind kind = proto::gen::environment::kAttributes[its].kind;
            if (kind != Kind::kInteger && (whole || (kind != Kind::kFloat && kind != Kind::kAngleDegrees)))
                return r.no(name + " cannot be converted to " + (whole ? "an integer" : "a float"));
            out.value = static_cast<i32>(its);
            return unbounded(out);
        }
        default: return false;
    }
}

// What an attribute is where the context is.
packs::AttributeValue attribute_of(const LootNumber& n, LootContext& ctx) {
    return ctx.level.environment(static_cast<u32>(n.value), ctx.has_origin ? ctx.origin : nullptr);
}

}  // namespace

bool read_number(LootReading& r, nbt::Tag tag, bool whole, LootNumber& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    out.whole = whole;
    if (tag.numeric()) {  // ConstantValue.INLINE_CODEC
        out.kind = N::kConstant;
        out.value = whole ? tag.as_int() : 0;
        out.part = whole ? 0.0f : tag.as_float();
        out.least = out.most = out.value;
        return true;
    }
    if (tag.type == nbt::kString) {
        out.kind = N::kNamed;
        out.name = loot_name(tag);
        out.bounded = false;
        if (out.name.empty()) return r.no("Not a number");
        return !r.known || named_number(r.known, out.name, whole) || r.no("Unknown number '" + out.name + "'");
    }
    if (tag.type != nbt::kCompound) return r.no("Not a number");
    if (!tag.get("type")) return r.missing("type");
    const std::string name = loot_name(tag.get("type"));
    const std::string_view plain = plain_loot_name(name);
    for (const Name& as : kNames) {
        if (as.name != plain || as.of == (whole ? Name::kFloats : Name::kInts)) continue;
        out.kind = as.kind;
        return fields_of(r, tag, as, whole, out);
    }
    return r.no("Unknown type of number '" + name + "'");
}

bool read_number(LootReading& r, nbt::Tag in, std::string_view key, bool whole, LootNumber& out) {
    const nbt::Tag tag = in.get(key);
    return tag ? read_number(r, tag, whole, out) : r.missing(key);
}

// ---------------------------------------------------------------------------- worked out

namespace {

bool wrong(std::string* why, std::string_view what) {
    if (why) *why = what;
    return false;
}
constexpr std::string_view kOverflow = "integer overflow", kByNought = "/ by zero";

bool to_int(i64 v, i32& out, std::string* why) {  // ContextIntProvider.longToIntSafe
    out = static_cast<i32>(v);
    return out == v || wrong(why, "Value " + std::to_string(v) + " can't be safely converted to int");
}

// Which of its terms a conditional, a dispatcher or a weighted list is - this time.
usize chosen(const LootNumber& n, LootContext& ctx) {
    if (n.kind == N::kWeighted) {
        i32 total = 0;
        for (const i32 w : n.weights) total += w;
        i32 at = ctx.next_int(total);  // WeightedList.Selector: the one whose stretch the draw falls into
        for (usize i = 0; i < n.weights.size(); ++i)
            if ((at -= n.weights[i]) < 0) return i;
        return 0;
    }
    if (n.kind == N::kConditional) return holds(n.conditions[0], ctx) ? 0 : 1;
    for (usize i = 0; i < n.conditions.size(); ++i)
        if (holds(n.conditions[i], ctx)) return i;
    return n.conditions.size();
}

// StoredNumberAccess.getNumericTag. False: there is no one number there.
bool stored(const LootNumber& n, LootContext& ctx, i32* whole, float* part) {
    base::ByteBuf bytes;
    nbt::Doc doc;
    if (!ctx.level.storage(n.name, n.path, bytes) ||
        doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().size() != 1)
        return false;
    const nbt::Tag found = *doc.root().elements().begin();
    if (!found.numeric()) return false;
    if (whole) *whole = found.as_int();  // (box().intValue())
    if (part) *part = found.as_float();
    return true;
}

const LootNumber* by_name(const LootNumber& n, LootContext& ctx) {
    return ctx.names < LootContext::kMostNames && ctx.pay(cost::kName) ? named_number(ctx.level.packs(), n.name, n.whole)
                                                                       : nullptr;
}
// What one costs to work out by itself: its terms pay as they are come to, but those that are nothing but a number.
bool paid(const LootNumber& n, LootContext& ctx) { return ctx.pay(1 + static_cast<i64>(n.terms.size() / 8)); }

bool int_pow(i32 x, i32 n, i32& out, std::string* why) {  // Math.powExact(int, int)
    if (n < 0) return wrong(why, "negative exponent");
    if (n == 0) return out = 1, true;
    if (x == 0 || x == 1) return out = x, true;
    if (x == -1) return out = (n & 1) == 0 ? 1 : -1, true;
    i32 p = 1;
    while (n > 1) {
        if (n & 1) p = java_mul(p, x);
        if (__builtin_mul_overflow(x, x, &x)) return wrong(why, kOverflow);
        n = static_cast<i32>(static_cast<u32>(n) >> 1);
    }
    return !__builtin_mul_overflow(p, x, &out) || wrong(why, kOverflow);
}

// Math.round(float): the nearest int, a half upwards.
i32 java_round(float v) {
    const double r = std::floor(static_cast<double>(v) + 0.5);
    return v != v ? 0 : r >= 2147483647.0 ? INT32_MAX : r <= -2147483648.0 ? INT32_MIN : static_cast<i32>(r);
}
// "(int) value", as Java casts a float.
i32 java_int(float v) {
    return v != v ? 0 : v >= 2147483648.0f ? INT32_MAX : v <= -2147483648.0f ? INT32_MIN : static_cast<i32>(v);
}
// "(int) Math.ceil((double) v)": Mth.ceil(float)
i32 ceil_of(float v) { return java_int(std::ceil(v)); }
float java_max(float a, float b) {
    if (a != a || b != b) return NAN;
    return a == 0.0f && b == 0.0f ? (std::signbit(a) ? b : a) : a > b ? a : b;
}
float java_min(float a, float b) {
    if (a != a || b != b) return NAN;
    return a == 0.0f && b == 0.0f ? (std::signbit(a) ? a : b) : a < b ? a : b;
}
float java_pow(float x, float y) {  // "(float) Math.pow((double) base, (double) exponent)"
    const double a = static_cast<double>(x), b = static_cast<double>(y);
    // (The C library's: of one it is one whatever the power, of which Java makes no number where the power is none.)
    if (b != b || (std::fabs(a) == 1.0 && std::isinf(b))) return NAN;
    return static_cast<float>(b == 2.0 ? a * a : std::pow(a, b));
}

}  // namespace

bool int_unsafe(const LootNumber& n, LootContext& ctx, i32& out, std::string* why) {
    if (n.kind == N::kConstant) return out = n.value, true;
    out = 0;
    if (!paid(n, ctx)) return false;
    const auto term = [&](usize i, i32& v) { return int_unsafe(n.terms[i], ctx, v, why); };
    i32 a, b;
    switch (n.kind) {
        case N::kNamed: {
            const LootNumber* const of = by_name(n, ctx);
            if (!of) return out = 0, true;
            ++ctx.names;
            const bool ok = int_unsafe(*of, ctx, out, why);
            --ctx.names;
            return ok;
        }
        case N::kEnvironmentAttribute: return out = attribute_of(n, ctx).whole, true;
        case N::kUniform:
            if (!term(0, a) || !term(1, b)) return false;
            out = ctx.next_between(a, b);
            return true;
        case N::kBinomial: {
            float p;
            if (!term(0, a) || !float_unsafe(n.terms[1], ctx, p, why)) return false;
            if (!std::isfinite(p)) return wrong(why, "Invalid value: " + base::java_float(p));  // getFloatOrThrow
            out = 0;
            for (i32 i = 0; i < a && ((i & 1) || ctx.pay()); ++i) out += ctx.next_float() < p;  // (two draws are one's worth)
            return true;
        }
        case N::kAbs:
            if (!term(0, a)) return false;
            if (a == INT32_MIN) return wrong(why, "Overflow to represent absolute value of Integer.MIN_VALUE");
            out = a < 0 ? -a : a;
            return true;
        case N::kNegate:
            if (!term(0, a)) return false;
            if (a == INT32_MIN) return wrong(why, kOverflow);
            out = -a;
            return true;
        case N::kConvert: {  // floatToIntSafe
            float v;
            if (!float_unsafe(n.terms[0], ctx, v, why)) return false;
            if (!std::isfinite(v)) return wrong(why, "Value " + base::java_float(v) + " can't be safely converted to int");
            // ("(long) value", which saturates)
            const i64 l = v >= 0x1p63f ? INT64_MAX : v <= -0x1p63f ? INT64_MIN : static_cast<i64>(v);
            return to_int(l, out, why);
        }
        case N::kAvg:
        case N::kAdd:
        case N::kMul: {
            i64 value = n.kind == N::kMul ? 1 : 0;
            for (usize i = 0; i < n.terms.size(); ++i) {
                if (!term(i, a)) return false;
                value = n.kind == N::kMul ? static_cast<i64>(static_cast<u64>(value) * static_cast<u64>(static_cast<i64>(a)))
                                          : java_add(value, static_cast<i64>(a));
            }
            if (n.kind == N::kAvg) {
                if (n.terms.empty()) return wrong(why, kByNought);
                value /= static_cast<i64>(n.terms.size());
            }
            return to_int(value, out, why);
        }
        case N::kMax:
        case N::kMin:
            out = n.kind == N::kMax ? INT32_MIN : INT32_MAX;
            for (usize i = 0; i < n.terms.size(); ++i) {
                if (!term(i, a)) return false;
                out = n.kind == N::kMax ? std::max(out, a) : std::min(out, a);
            }
            return true;
        case N::kSub:
            if (!term(0, a) || !term(1, b)) return false;
            return !__builtin_sub_overflow(a, b, &out) || wrong(why, kOverflow);
        case N::kMod:
        case N::kFloorMod:
        case N::kDiv:
        case N::kFloorDiv: {
            if (!term(0, a) || !term(1, b)) return false;
            if (b == 0) return wrong(why, kByNought);
            const bool out_of_int = a == INT32_MIN && b == -1;  // (of which Java's own division is what it began with)
            const i32 left = out_of_int ? 0 : a % b;
            if (n.kind == N::kMod) return out = left, true;
            if (n.kind == N::kFloorMod) return out = left != 0 && (left ^ b) < 0 ? left + b : left, true;
            const i32 q = out_of_int ? INT32_MIN : a / b;
            if (n.kind == N::kDiv) return out = q, true;
            if (out_of_int) return wrong(why, kOverflow);  // floorDivExact
            out = left != 0 && (a ^ b) < 0 ? q - 1 : q;
            return true;
        }
        case N::kPow:
            if (!term(0, a) || !term(1, b)) return false;
            if (a == 0 && b == 0) return wrong(why, "Result of 0 to the power of 0 is undefined");
            return int_pow(a, b, out, why);
        case N::kConditional:
        case N::kDispatcher:
        case N::kWeighted: return term(chosen(n, ctx), out);
        case N::kScore: {
            // "scoreHolder = target.getScoreHolder(context); if (scoreHolder == null) return null"
            const u32 who = n.of_target ? ctx.of(n.target) : LootLevel::kNobody;
            const bool some = !n.of_target || who != LootLevel::kNobody;
            if (some && ctx.level.score(n.of_target ? ctx.level.score_name(who) : n.holder, n.name, out)) return true;
            return term(0, out);
        }
        case N::kStorage: return stored(n, ctx, &out, nullptr) || term(0, out);
        default: out = 0; return true;
    }
}

bool float_unsafe(const LootNumber& n, LootContext& ctx, float& out, std::string* why) {
    if (n.kind == N::kConstant) return out = n.part, true;
    out = 0.0f;
    if (!paid(n, ctx)) return false;
    const auto term = [&](usize i, float& v) { return float_unsafe(n.terms[i], ctx, v, why); };
    float a, b;
    switch (n.kind) {
        case N::kNamed: {
            const LootNumber* const of = by_name(n, ctx);
            if (!of) return out = 0.0f, true;
            ++ctx.names;
            const bool ok = float_unsafe(*of, ctx, out, why);
            --ctx.names;
            return ok;
        }
        case N::kUniform:  // Mth.nextFloat
            if (!term(0, a) || !term(1, b)) return false;
            out = a >= b ? a : ctx.next_float() * (b - a) + a;
            return true;
        case N::kEnvironmentAttribute: {
            const packs::AttributeValue its = attribute_of(n, ctx);
            const bool is_int = proto::gen::environment::kAttributes[n.value].kind == proto::gen::environment::Kind::kInteger;
            return out = is_int ? static_cast<float>(its.whole) : its.number, true;
        }
        case N::kEnchantmentLevel: {
            const LevelValue& amount = n.by_level.front();
            if (!ctx.pay(amount.nodes)) return false;
            out = amount.at(std::max(ctx.enchantment_level, 0));  // (of none it is what the value is at no level)
            return true;
        }
        case N::kConvert: {  // "(float) value"
            i32 v;
            if (!int_unsafe(n.terms[0], ctx, v, why)) return false;
            out = static_cast<float>(v);
            return true;
        }
        case N::kAvg:
        case N::kAdd:
        case N::kMul:
        case N::kLength:
        case N::kMax:
        case N::kMin:
            out = n.kind == N::kMul ? 1.0f : n.kind == N::kMax ? -3.4028235e38f : n.kind == N::kMin ? 3.4028235e38f : 0.0f;
            for (usize i = 0; i < n.terms.size(); ++i) {
                if (!term(i, a)) return false;
                switch (n.kind) {
                    case N::kMul: out *= a; break;
                    case N::kLength: out += a * a; break;
                    case N::kMax: out = java_max(out, a); break;
                    case N::kMin: out = java_min(out, a); break;
                    default: out += a; break;
                }
            }
            if (n.kind == N::kAvg) out /= static_cast<float>(n.terms.size());  // (of none: no number)
            if (n.kind == N::kLength) out = static_cast<float>(std::sqrt(static_cast<double>(out)));
            return true;
        case N::kMod:  // "rightValue = right(); if (rightValue == 0) return NaN; return left() % rightValue"
            if (!term(1, b)) return false;
            if (b == 0.0f) return out = NAN, true;
            if (!term(0, a)) return false;
            out = std::fmod(a, b);
            return true;
        case N::kSub:
        case N::kDiv:
            if (!term(0, a) || !term(1, b)) return false;
            out = n.kind == N::kSub ? a - b : a / b;
            return true;
        case N::kPow:
            if (!term(0, a) || !term(1, b)) return false;
            out = a == 0.0f && b == 0.0f ? NAN : java_pow(a, b);
            return true;
        case N::kConditional:
        case N::kDispatcher:
        case N::kWeighted: return term(chosen(n, ctx), out);
        case N::kStorage: return stored(n, ctx, nullptr, &out) || term(0, out);
        case N::kAbs:
        case N::kCeil:
        case N::kCos:
        case N::kFloor:
        case N::kNegate:
        case N::kRound:
        case N::kSin:
        case N::kSqrt:
        case N::kTruncate: {
            if (!term(0, a)) return false;
            const double d = static_cast<double>(a);
            switch (n.kind) {
                case N::kAbs: out = std::fabs(a); break;
                case N::kCeil: out = static_cast<float>(ceil_of(a)); break;
                case N::kCos: out = phys::mth_cos(d); break;
                case N::kFloor: out = static_cast<float>(std::floor(d)); break;
                case N::kNegate: out = -a; break;
                case N::kRound: out = static_cast<float>(java_round(a)); break;
                case N::kSin: out = phys::mth_sin(d); break;
                case N::kSqrt: out = static_cast<float>(std::sqrt(d)); break;
                default: out = static_cast<float>(a > 0.0f ? std::floor(d) : std::ceil(d)); break;
            }
            return true;
        }
        default: out = 0.0f; return true;
    }
}

i32 int_of(const LootNumber& n, LootContext& ctx) {
    i32 v;
    return int_unsafe(n, ctx, v) ? v : 0;
}
float float_of(const LootNumber& n, LootContext& ctx) {
    float v;
    return float_unsafe(n, ctx, v) && std::isfinite(v) ? v : 0.0f;
}

// ---------------------------------------------------------------------------- ranges

bool read_range(LootReading& r, nbt::Tag in, std::string_view key, bool whole, LootRange& out) {
    const nbt::Tag tag = in.get(key);
    if (!tag) return r.missing(key);
    // "Codec.either(POINT_CODEC, LINE_CODEC)": what is a number is the one, and what is none - a compound without a type - the
    // other, of which nothing has to be there.
    if (tag.type != nbt::kCompound || tag.get("type")) {
        out.point = true;
        return read_number(r, tag, whole, out.ends.emplace_back());
    }
    const nbt::Tag min = tag.get("min"), max = tag.get("max");
    out.has_min = static_cast<bool>(min), out.has_max = static_cast<bool>(max);
    return (!min || read_number(r, min, whole, out.ends.emplace_back())) &&
           (!max || read_number(r, max, whole, out.ends.emplace_back()));
}
// (The upper end is asked for where the lower one has let it through, and not before: it may draw.)
bool LootRange::test(LootContext& ctx, i32 v) const {
    if (point) return int_of(ends[0], ctx) == v;
    return !(has_min && v < int_of(ends[0], ctx)) && !(has_max && v > int_of(ends[has_min ? 1 : 0], ctx));
}
bool LootRange::test(LootContext& ctx, float v) const {
    if (point) return float_of(ends[0], ctx) == v;
    return !(has_min && v < float_of(ends[0], ctx)) && !(has_max && v > float_of(ends[has_min ? 1 : 0], ctx));
}

// ---------------------------------------------------------------------------- by the level of an enchantment

namespace {
bool read_level_shape(LootReading& r, nbt::Tag in, std::string_view key, LevelValue& out);
}
bool read_level_value(LootReading& r, nbt::Tag in, std::string_view key, LevelValue& out) {
    if (!read_level_shape(r, in, key, out)) return false;
    for (const LevelValue& t : out.terms) out.nodes += t.nodes;
    return true;
}
namespace {
bool read_level_shape(LootReading& r, nbt::Tag in, std::string_view key, LevelValue& out) {
    const LootReading::Deeper deeper(r);
    if (!deeper) return false;
    const nbt::Tag tag = in.get(key);
    if (!tag) return r.missing(key);
    if (tag.numeric()) return out.a = tag.as_float(), true;
    if (tag.type != nbt::kCompound) return r.no("Not a value of a level: " + std::string(key));
    const auto number = [&](std::string_view field, float& v) {
        const nbt::Tag f = tag.get(field);
        if (!f.numeric()) return r.missing(field);
        v = f.as_float();
        return true;
    };
    const auto term = [&](std::string_view field) { return read_level_value(r, tag, field, out.terms.emplace_back()); };
    const std::string name = loot_name(tag.get("type"));
    const std::string_view type = plain_loot_name(name);
    using L = LevelValue;
    if (type == "clamped") {
        out.kind = L::kClamped;
        if (!term("value") || !number("min", out.a) || !number("max", out.b)) return false;
        return out.b > out.a || r.no("Max must be larger than min");
    }
    if (type == "fraction") return out.kind = L::kFraction, term("numerator") && term("denominator");
    if (type == "levels_squared") return out.kind = L::kLevelsSquared, number("added", out.a);
    if (type == "linear") return out.kind = L::kLinear, number("base", out.a) && number("per_level_above_first", out.b);
    if (type == "exponent") return out.kind = L::kExponent, term("base") && term("power");
    if (type == "lookup") {
        out.kind = L::kLookup;
        const nbt::Tag values = tag.get("values");
        if (!values.collection()) return r.missing("values");
        for (const nbt::Tag v : values.elements()) {
            if (!v.numeric()) return r.no("Not a number");
            out.values.push_back(v.as_float());
        }
        return term("fallback");
    }
    return r.no("Unknown type of a level's value '" + name + "'");
}
}  // namespace

float LevelValue::at(i32 level) const {
    switch (kind) {
        case kClamped: {  // Mth.clamp: "value < min ? min : Math.min(value, max)"
            const float v = terms[0].at(level);
            return v < a ? a : java_min(v, b);
        }
        case kFraction: {
            const float denominator = terms[1].at(level);
            return denominator == 0.0f ? 0.0f : terms[0].at(level) / denominator;
        }
        case kLevelsSquared: return static_cast<float>(java_mul(level, level)) + a;
        case kLinear: return a + b * static_cast<float>(java_sub(level, 1));
        case kExponent: return java_pow(terms[0].at(level), terms[1].at(level));
        case kLookup:  // "level <= values.size() ? values.get(level - 1) : fallback" - of no level that is an exception
            if (level >= 1 && static_cast<usize>(level) <= values.size()) return values[static_cast<usize>(level) - 1];
            return level < 1 ? 0.0f : terms[0].at(level);
        default: return a;
    }
}

}  // namespace server
