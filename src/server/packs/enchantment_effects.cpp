// SPDX-License-Identifier: GPL-3.0-or-later
// EnchantmentValueEffect and its kinds (AddValue, AllOf.ValueEffects, MultiplyValue, RemoveBinomial, ScaleExponentially,
// SetValue), ConditionalEffect, Enchantment.applyEffects - 26.3 -, and what a tag changes of all that is read of an enchantment.
#include "server/packs/enchantment_effects.hpp"

#include <algorithm>
#include <cmath>

#include "nbt/nbt.hpp"
#include "proto/entity_codec.hpp"
#include "server/packs/allowance.hpp"

namespace server::packs {

namespace {

// RemoveBinomial.process: how many of `n` are let off, each at the chance `p`. A draw each; of more than 128, unless nearly none
// or nearly all would be, one of the normal distribution that so many are near to. (Vanilla draws two thousand million times
// where a chance of nought meets a number as large: here as often as there is something to pay with - two draws a unit.)
float remove_binomial(float n, float p, const Draws& draws, LootWork& work) {
    i32 drop = 0;
    if (n <= 128.0f || n * p < 20.0f || n * (1.0f - p) < 20.0f) {
        for (i32 y = 0; static_cast<float>(y) < n; ++y) {
            if ((y & 1) == 0 && !work.pay()) break;
            drop += draws.next_float(draws.user) < p;
        }
    } else {
        const double mean = std::floor(static_cast<double>(n * p));
        const double spread = std::sqrt(static_cast<double>(n * p * (1.0f - p)));
        // "(int) Math.round(miu + random.nextGaussian() * sigma)": a long, of which the lower half is kept - where it is one of
        // those a float may count, that is the number itself; then "Math.clamp(drop, 0, (int) n)".
        drop = proto::java_int(std::floor(mean + draws.next_gaussian(draws.user) * spread + 0.5));
        drop = std::min(std::max(drop, 0), std::max(proto::java_int(static_cast<double>(n)), 0));
    }
    return n - static_cast<float>(drop);
}

}  // namespace

float ValueEffect::process(i32 level, const Draws& draws, float value, LootWork& work) const {
    if (!work.pay()) return value;
    switch (kind) {
        case kAdd: return value + by.at(level);
        case kMultiply: return value * by.at(level);
        case kSet: return by.at(level);
        case kRemoveBinomial: return remove_binomial(value, by.at(level), draws, work);
        case kExponential:  // "(float) ((double) inputValue * Math.pow((double) base, (double) exponent))"
            return static_cast<float>(static_cast<double>(value) *
                                      std::pow(static_cast<double>(by.at(level)), static_cast<double>(exponent.at(level))));
        case kAllOf:
            for (const ValueEffect& t : terms) value = t.process(level, draws, value, work);
            return value;
    }
    return value;
}

void modify(const EnchantmentDoes& does, Does which, i32 level, LootContext& ctx, const Draws& draws, float& value) {
    for (const ConditionalValue& v : does.values_of(which)) {
        if (UNLIKELY(ctx.spent())) return;
        // (Of a value of many parts those are paid for ahead, which `process` counts one for one: a table by levels, a fraction
        // of fractions.)
        if (!v.needs.hold(ctx) || !ctx.pay(v.effect.nodes)) continue;
        value = v.effect.process(level, draws, value, *ctx.level.work);
    }
}

// ---------------------------------------------------------------------------- tags

bool Requirements::other_with(const proto::Tags& now) const {
    return std::ranges::any_of(tags, [&](const TagRead& read) { return read.is_another_in(now); });
}
void Requirements::read_again(Allowance* may) {
    nbt::Doc doc;
    std::string why;
    Requirements again;
    LootReading r{nullptr, why};
    r.tags = &again.tags, r.again = true;
    if (doc.parse(said, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone ||
        !read_condition(r, doc.root(), again.condition.emplace_back()))
        return;
    usize kept = said.size() * kOfAByte;
    for (const TagRead& t : again.tags) kept += sizeof t + t.members.size() * kOfAMember;
    if (may && !may->keep(kept)) return;
    condition = std::move(again.condition), tags = std::move(again.tags);
}

namespace {

// Whether anything in it is another with these tags; and that, where it is.
bool follow(EntityEffect& e, const proto::Tags& tags, Allowance* may) {
    bool other = e.set.with(tags, may);
    for (EntityEffect& t : e.terms) other |= follow(t, tags, may);
    if (e.explosion && !e.explosion->immune.tag.empty()) {
        Explosion now = *e.explosion;
        if (now.immune.with(tags, may)) e.explosion = std::make_shared<const Explosion>(std::move(now)), other = true;
    }
    if (e.replaces) {
        Replaces now = *e.replaces;
        bool changed = now.state.with(tags, may);
        for (BlockPredicate& p : now.predicate) changed |= p.with(tags, may);
        if (changed) e.replaces = std::make_shared<const Replaces>(std::move(now)), other = true;
    }
    return other;
}
bool follow(Requirements& needs, const proto::Tags& tags, Allowance* may) {
    if (!needs.other_with(tags)) return false;
    needs.read_again(may);
    return true;
}

}  // namespace

std::shared_ptr<const EnchantmentEffects> with_tags(std::shared_ptr<const EnchantmentEffects> effects, const proto::Tags& tags,
                                                    Allowance* may) {
    const proto::ThreadTags of_these(&tags);
    std::shared_ptr<EnchantmentEffects> made;
    const usize enchantments = effects->all.size();
    for (usize i = 0; i < enchantments + effects->cubes.size(); ++i) {
        const std::shared_ptr<const EnchantmentDoes>& was = i < enchantments ? effects->all[i] : effects->cubes[i - enchantments];
        if (!was) continue;
        auto now = std::make_shared<EnchantmentDoes>(*was);
        bool other = false;
        for (auto& [does, list] : now->values)
            for (ConditionalValue& v : list) other |= follow(v.needs, tags, may);
        for (auto& [does, list] : now->effects)
            for (ConditionalEffect& e : list) other |= follow(e.needs, tags, may) | follow(e.effect, tags, may);
        if (!other) continue;
        if (!made) made = std::make_shared<EnchantmentEffects>(*effects);
        (i < enchantments ? made->all[i] : made->cubes[i - enchantments]) = std::move(now);
    }
    return made ? std::shared_ptr<const EnchantmentEffects>(std::move(made)) : effects;
}

}  // namespace server::packs
