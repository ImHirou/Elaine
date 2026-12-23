// SPDX-License-Identifier: GPL-3.0-or-later
// At whom a warden is angry, and how much (net.minecraft.world.entity.monster.warden.AngerManagement, its Sorter,
// AngerLevel, 26.3): the book alone, which knows of nobody but by a handle and a UUID - who may be one is asked of the warden
// (mob_warden.cpp).
//
// Everybody it has heard, smelt, bumped into or been hurt by is a suspect, with a number that goes down by one a second. From
// eighty on it is angry at them. Whoever is not in its level any more is remembered by their UUID, and is a suspect again once
// they are back.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "base/types.hpp"

namespace server {

// AngerLevel.byAnger: the highest whose getMinimumAnger is no more than that.
enum class AngerLevel : u8 { kCalm, kAgitated, kAngry };
inline constexpr i32 kAgitatedFrom = 40, kAngryFrom = 80;
constexpr AngerLevel anger_level(i32 anger) {
    return anger >= kAngryFrom ? AngerLevel::kAngry : anger >= kAgitatedFrom ? AngerLevel::kAgitated : AngerLevel::kCalm;
}

// All nought as it is made (it stands behind a mind); `list` is the heap's, and goes with it (end_own).
struct WardenAnger {
    static constexpr i32 kMost = 150;  // MAX_ANGER: what one more thing makes of it at the most
    // How many of a tag's list are taken, however many it has: the first, which are the ones a warden that was saved was angriest
    // at.
    static constexpr u32 kOfTag = 256;
    struct Suspect {
        u64 who;  // an entity::Handle; 0: one that is known by its UUID alone
        Uuid id;
        u64 life;  // which of a player's lives it is about: vanilla has a ServerPlayer for each, and a dead one is no suspect
        i32 anger;
        bool player;  // "entity instanceof Player" (of one that is here)
    };
    // What the warden's tick finds of one that is here (AngerManagement.tick): `validEntity` holds; it does not, or it is dead;
    // it is in the level no more, and may come back (CHANGED_DIMENSION, UNLOADED_TO_CHUNK, UNLOADED_WITH_PLAYER).
    enum class Found : u8 { kValid, kInvalid, kAway };

    Suspect* list;         // suspects with angerBySuspect, in the order the Sorter leaves them in; behind them angerByUuid
    u32 here, count, cap;  // how many of it are the former, and all of them
    i32 highest;           // highestAnger
    i32 delay;             // conversionDelay

    WardenAnger() = default;
    ~WardenAnger() { std::free(list); }
    WardenAnger(const WardenAnger&) = delete;
    WardenAnger& operator=(const WardenAnger&) = delete;

    const Suspect* find(u64 who) const {
        for (u32 i = 0; i < here; ++i)
            if (list[i].who == who) return &list[i];
        return nullptr;
    }
    // "angerBySuspect.getInt(entity)": nought of one that is none.
    i32 of(u64 who) const {
        const Suspect* s = find(who);
        return s ? s->anger : 0;
    }
    // getActiveAnger(currentTarget), of 0 for null.
    i32 active(u64 target) const { return target == 0 ? highest : of(target); }

    // increaseAnger(entity, increment): what it comes to. One that is new brings along what is known of its UUID - over the most
    // there is, too: only the next thing it does holds it to that. (A player that has died since is one that is new.)
    i32 increase(u64 who, const Uuid& id, bool player, u64 life, i32 by) {
        i32 now;
        Suspect* s = const_cast<Suspect*>(find(who));
        if (UNLIKELY(s && s->life != life)) remove(static_cast<u32>(s - list)), s = nullptr;
        if (s) {
            now = s->anger = std::min(kMost, java_add(s->anger, by));
        } else {
            now = std::min(kMost, by);
            for (u32 i = here; i < count; ++i) {
                if (!(list[i].id == id)) continue;
                now = java_add(now, list[i].anger);
                remove(i);
                break;
            }
            enter({who, id, life, now, player});
        }
        sort();
        return now;
    }
    // clearAnger(entity)
    void clear(u64 who) {
        if (const Suspect* s = find(who)) remove(static_cast<u32>(s - list));
        sort();
    }
    // The constructor's list, of a tag: "angerByUuid.put(..)" - the last word on one that is named twice holds.
    void know(const Uuid& id, i32 anger) {
        for (u32 i = here; i < count; ++i)
            if (list[i].id == id) return void(list[i].anger = anger);
        reserve(count + 1);
        list[count++] = {0, id, 0, anger, false};
    }
    void forget_all() { here = count = 0, highest = 0; }

    // tick(level, validEntity), once a second. `seek(suspect)`: is somebody of its UUID in the level now? Then it says who,
    // whether that is a player, and which life - asked every other time -; `look(suspect)`: Found.
    template <class Seek, class Look>
    void tick(Seek&& seek, Look&& look) {
        if (--delay <= 0) {
            // convertFromUuids
            for (u32 i = here; i < count; ++i) {
                Suspect s = list[i];
                if (!seek(s)) continue;
                list[i] = list[here];  // (one that was looked for already: the order of those is nobody's)
                list[here++] = s;
            }
            delay = 2;  // CONVERSION_DELAY
        }
        u32 known = here;
        for (u32 i = here; i < count; ++i)
            if (list[i].anger > 1) list[known] = list[i], --list[known++].anger;
        count = known;
        for (u32 i = 0; i < here;) {
            Suspect s = list[i];
            const Found found = s.anger <= 1 ? Found::kInvalid : look(s);
            if (LIKELY(found == Found::kValid)) {
                --list[i++].anger;
                continue;
            }
            remove(i);
            if (found == Found::kAway) know(s.id, s.anger - 1);
        }
        sort();
    }

  private:
    void reserve(u32 n) {
        if (LIKELY(n <= cap)) return;
        cap = std::max<u32>(8, cap * 2);
        list = static_cast<Suspect*>(std::realloc(list, cap * sizeof(Suspect)));
        if (!list) std::abort();
    }
    // One more that is here, behind the others that are.
    void enter(const Suspect& s) {
        reserve(count + 1);
        if (here != count) list[count] = list[here];  // (the order of those known by their UUID is nobody's: a hash map's)
        list[here++] = s, ++count;
    }
    void remove(u32 at) {
        std::memmove(list + at, list + at + 1, (count - at - 1) * sizeof(Suspect));
        --count, here -= at < here;
    }
    // Sorter.compare: whom it is angry at before the others, of those a player first, then by how angry it is.
    static bool before(const Suspect& a, const Suspect& b) {
        const bool angry = a.anger >= kAngryFrom, other = b.anger >= kAngryFrom;
        if (angry != other) return angry;
        if (a.player != b.player) return a.player;
        return a.anger > b.anger;
    }
    // sortAndUpdateHighestAnger. (List.sort keeps the order of two that are alike, and compares each with another: the highest is
    // the highest of all.) One thing changes at a time: they are nearly in order, and moved where they are.
    void sort() {
        highest = 0;
        for (u32 i = 0; i < here; ++i) {
            const Suspect s = list[i];
            u32 at = i;
            for (; at > 0 && before(s, list[at - 1]); --at) list[at] = list[at - 1];
            list[at] = s;
        }
        for (u32 i = 0; i < here; ++i) highest = here == 1 ? list[i].anger : std::max(highest, list[i].anger);
    }
};

}  // namespace server
