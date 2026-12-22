// SPDX-License-Identifier: GPL-3.0-or-later
#include "entity/effects.hpp"

#include <algorithm>
#include <cmath>

#include "proto/entity_codec.hpp"

namespace entity {

// (The most ticks there are, 2147483647, are 2147483648.0f - and a stack's potion_duration_scale may be any: Mth.floor's cast
// saturates.)
Effect Effect::scaled(float scale) const {
    Effect out = *this;
    if (!infinite() && duration != 0)
        out.duration = std::max(proto::floor_int(static_cast<double>(static_cast<float>(duration) * scale)), 1);
    return out;
}

namespace {

// MobEffectInstance.update, of the instance `at` of a chain: chain[at] is `this`, chain[at + 1]
// its hiddenEffect. (The top of an Active is passed as a chain of its own making: see below.)
bool update_at(std::vector<Effect>& chain, usize at, const Effect& o) {
    bool changed = false;
    if (o.amplifier > chain[at].amplifier) {
        if (o.shorter_than(chain[at])) {
            // "prev = hiddenEffect; hiddenEffect = new MobEffectInstance(this); hiddenEffect.hiddenEffect = prev"
            const Effect copy = chain[at];
            chain.insert(chain.begin() + static_cast<std::ptrdiff_t>(at) + 1, copy);
        }
        chain[at].amplifier = o.amplifier;
        chain[at].duration = o.duration;
        changed = true;
    } else if (chain[at].shorter_than(o)) {
        if (o.amplifier == chain[at].amplifier) {
            chain[at].duration = o.duration;
            changed = true;
        } else if (at + 1 == chain.size()) {
            chain.push_back(o);  // "hiddenEffect = new MobEffectInstance(takeOver)": and nothing changed
            chain.back().effect = chain[at].effect;
        } else {
            update_at(chain, at + 1, o);  // "hiddenEffect.update(takeOver)", its answer unread
        }
    }
    Effect& self = chain[at];
    if ((!o.ambient() && self.ambient()) || changed) {
        self.flags = static_cast<u8>((self.flags & ~Effect::kAmbient) | (o.flags & Effect::kAmbient));
        changed = true;
    }
    if (o.visible() != self.visible()) {
        self.flags ^= Effect::kVisible;
        changed = true;
    }
    if (o.show_icon() != self.show_icon()) {
        self.flags ^= Effect::kShowIcon;
        changed = true;
    }
    return changed;
}

}  // namespace

bool Active::update(const Effect& take_over) {
    // One chain, this instance at its head: nearly always it is the head alone, and stays that.
    hidden.insert(hidden.begin(), now);
    const bool changed = update_at(hidden, 0, take_over);
    now = hidden.front();
    hidden.erase(hidden.begin());
    return changed;
}

void Active::tick_down() {
    // "if (hiddenEffect != null) hiddenEffect.tickDownDuration(); duration = mapDuration(d -> d - 1)"
    for (usize i = hidden.size(); i-- > 0;)
        if (!hidden[i].infinite() && hidden[i].duration != 0) hidden[i].duration = java_sub(hidden[i].duration, 1);
    if (!now.infinite() && now.duration != 0) --now.duration;
}

bool Active::downgrade() {
    if (now.duration != 0 || hidden.empty()) return false;
    now.details_from(hidden.front());
    hidden.erase(hidden.begin());
    return true;
}

Moving moving_after_tick(std::span<const Active> effects, bool ticked) {
    Moving out;
    for (const Active& have : effects) {
        if (!((kMovingEffects >> have.now.effect) & 1) || !have.now.remaining()) continue;
        Effect then = have.now;
        if (UNLIKELY(ticked)) {
            // (as it is)
        } else if (UNLIKELY(!have.hidden.empty())) {  // (MobEffectInstance.tickServer, of a copy)
            Active copy = have;
            copy.tick_down();
            copy.downgrade();
            then = copy.now;
        } else if (!then.infinite()) {
            --then.duration;
        }
        if (!then.remaining()) continue;
        switch (then.effect) {
            case fx::kLevitation: out.levitation = static_cast<u16>(then.amplifier + 1); break;
            case fx::kSlowFalling: out.slow_falling = true; break;
            case fx::kDolphinsGrace: out.dolphins_grace = true; break;
            case fx::kJumpBoost: out.jump_boost = static_cast<u16>(then.amplifier + 1); break;
            default: out.weaving = true; break;
        }
    }
    return out;
}

EffectParticle particle_of(const Effect& e) {
    const fx::Info& info = fx::kInfo[e.effect];
    if (info.particle != fx::kNone) return {info.particle, 0};
    // "ColorParticleOption.create(ENTITY_EFFECT, ARGB.color(isAmbient ? AMBIENT_ALPHA : 255, color))"
    return {fx::kColouredParticle, ((e.ambient() ? fx::kAmbientAlpha : 255u) << 24) | (info.colour & 0xFFFFFFu)};
}

const Active* Effects::get(u32 slot, u32 effect) const {
    for (const Active& a : list(slot))
        if (a.now.effect == effect) return &a;
    return nullptr;
}

std::span<const Active> Effects::list(u32 slot) const {
    if (slot >= of_slot_.size() || !of_slot_[slot]) return {};
    return own_[of_slot_[slot] - 1].list;
}

std::span<const EffectParticle> Effects::particles(u32 slot) const {
    if (slot >= of_slot_.size() || !of_slot_[slot]) return {};
    return own_[of_slot_[slot] - 1].shown;
}

Effects::Own& Effects::own(u32 slot) {
    if (slot >= of_slot_.size()) of_slot_.resize(slot + 1, 0);
    if (!of_slot_[slot]) {
        if (!free_.empty()) {
            of_slot_[slot] = free_.back();
            free_.pop_back();
        } else {
            own_.emplace_back();
            of_slot_[slot] = static_cast<u32>(own_.size());
        }
    }
    return own_[of_slot_[slot] - 1];
}

Active* Effects::find(u32 slot, u32 effect) {
    if (!has(slot, effect)) return nullptr;
    for (Active& a : own_[of_slot_[slot] - 1].list)
        if (a.now.effect == effect) return &a;
    return nullptr;
}

Active& Effects::put(u32 slot, const Effect& e) {
    Own& o = own(slot);
    o.mask |= 1ull << e.effect;
    return o.list.emplace_back(Active{e, {}});
}

bool Effects::take(u32 slot, u32 effect, Active& out) {
    if (!has(slot, effect)) return false;
    Own& o = own_[of_slot_[slot] - 1];
    const auto it = std::find_if(o.list.begin(), o.list.end(), [&](const Active& a) { return a.now.effect == effect; });
    out = std::move(*it);
    o.list.erase(it);
    o.mask &= ~(1ull << effect);
    return true;
}

void Effects::take_all(u32 slot, std::vector<Active>& out) {
    out.clear();
    if (!any(slot)) return;
    Own& o = own_[of_slot_[slot] - 1];
    out.swap(o.list);
    o.mask = 0;
}

bool Effects::update_particles(u32 slot, bool none_shown) {
    if (slot >= of_slot_.size() || !of_slot_[slot]) return false;
    Own& o = own_[of_slot_[slot] - 1];
    std::vector<EffectParticle> now;
    if (!none_shown)
        for (const Active& a : o.list)
            if (a.now.visible()) now.push_back(particle_of(a.now));
    // SynchedEntityData.set tells of a value that is not equal to the one it had - and a list with
    // a ColorParticleOption in it never is: that class has no equals, and every look at the effects
    // makes new ones. So a swirl is told again whenever the effects were looked at; a particle that
    // is one object for all (a SimpleParticleType: an omen's, a gust's) is itself, and is not.
    const bool told = now != o.shown || std::any_of(now.begin(), now.end(),
                                                    [](const EffectParticle& p) { return p.type == fx::kColouredParticle; });
    o.shown = std::move(now);
    return told;
}

void Effects::destroy(u32 slot) {
    if (slot >= of_slot_.size() || !of_slot_[slot]) return;
    own_[of_slot_[slot] - 1] = {};
    free_.push_back(of_slot_[slot]);
    of_slot_[slot] = 0;
}

void Effects::drop_if_empty(u32 slot) {
    if (slot >= of_slot_.size() || !of_slot_[slot]) return;
    const Own& o = own_[of_slot_[slot] - 1];
    if (o.list.empty() && o.shown.empty()) destroy(slot);
}

}  // namespace entity
