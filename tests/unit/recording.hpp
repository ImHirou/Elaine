// SPDX-License-Identifier: GPL-3.0-or-later
// What tools/vanilla/physics_probe.py recorded on a vanilla server, as a test reads it: the scenarios of a lot, the blocks each
// was built of, and the state of its entities after every tick - and where that server ticked them. physics_test.cpp replays the
// most of them, boat_test.cpp the boats.
//
// The file (little-endian; see `emit` in the probe):
//   "PHYSVEC1"
//   i32 chunk x, z of the bot, i32 the server's simulation distance,
//   u32 n, n x (i32 chunk x0, z0, x1, z1)                    chunks that were force-loaded
//   u32 scenarios, then per scenario
//     str name, u8 kind (item, tnt, armor_stand, pig, falling_block), u8 summoned on the ground, f64 step height (-1: the type's)
//     u32 n, n x (i32 x, y, z, str block)                    the blocks, "minecraft:oak_stairs[facing=east]"
//     u32 n, n x (u32 tick, i32 x, y, z, str block)          blocks set after that tick was recorded
//     u32 n, n x (i32 entity id, u32 states, states x (u8 flags: 1 on the ground, 2 gone; i32 fuse; f64 x 7))
//   str: u8 length, bytes.
// physics_falling.bin is a second recording in the same form: falling blocks (FallingBlockEntity),
// made when they were ported, beside the first instead of into it. physics_fluids.bin is a third:
// what is in water and lava - and on fire - in the second form of the file, "PHYSVEC2":
//     ... f64 step height, str entity type ("minecraft:giant"), u8 an item's stack does not burn
//     ... states x (u8 flags; i32 fuse; f64 x 7; i16 Fire; i16 an item's Health)
// physics_attributes.bin is in the third ("PHYSVEC3": the attributes a scenario's entities were
// summoned with), and physics_hurt.bin - what a tick takes of something that has health - in the
// fourth, "PHYSVEC4": behind every state
//     ... f32 Health, i16 Air, i16 HurtTime, i16 DeathTime
// of what lives. There an entity is "gone" from the tick it dies in: no selector finds the dying.
// physics_orbs.bin - experience orbs - is in the sixth, "PHYSVEC6": behind the force-loaded chunks
//     ... f64 x, y, z                                         where the bot stood
// for an orb within eight blocks of a player is drawn to it (and one the bot would take ends before that).
// What has been recorded since - what flies, boats - is in the seventh, "PHYSVEC7": behind every state
//     ... f32 yRot, f32 xRot, u8 an arrow is in the ground, u8 how long it shakes, i16 how long it has been there
#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "entity/attributes.hpp"
#include "entity/effects.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

namespace recording {

namespace entity_type = proto::gen::entity_type;

struct State {
    double pos[3], vel[3], fall;
    bool on_ground, gone;
    i32 fuse;
    i16 fire = 0, health = 0;  // (the second form: Fire, and an item's Health)
    float life = 0;            // (the fourth: what lives has of health, of air, and how long it flinches and dies)
    i16 air = 0, hurt_time = 0, death_time = 0;
    float rot[2] = {0, 0};  // (the seventh: how it is turned - yRot, xRot - and what an arrow keeps)
    bool in_ground = false;
    u8 shake = 0;
    i16 arrow_life = 0;
};
struct Entity {
    i32 id;
    std::vector<State> states;
};
struct BlockAtPos {
    i32 x, y, z;
    std::string block;
};
struct Event {
    u32 tick;
    BlockAtPos block;
};
enum class Kind : u8 { kItem, kTnt, kArmorStand, kPig, kFallingBlock, kLiving, kOrb, kShot };
struct Scenario {
    std::string name;
    Kind kind;
    bool on_ground;
    double step_height;
    u32 type = 0;                                            // entity_type
    bool fireproof = false;                                  // an item's stack does not burn
    bool burns = false;                                      // the recording has Fire and Health: they are compared
    bool lives = false;                                      // ...and what a living entity has of health and air
    std::vector<std::pair<std::string, double>> attributes;  // (the third form) what it was summoned with: name, base
    std::vector<entity::Active> effects;                     // (the fifth) ...and its effects, as LivingEntity loads them
    std::vector<BlockAtPos> blocks;
    std::vector<Event> events;
    std::vector<Entity> entities;
};

class VectorReader {
  public:
    VectorReader(const unsigned char* p, usize n) : p_(p), end_(p + n) {}
    template <class T>
    T get() {
        T v;
        if (p_ + sizeof(T) > end_) std::abort();
        std::memcpy(&v, p_, sizeof(T));
        p_ += sizeof(T);
        return v;
    }
    std::string str() {
        const u8 n = get<u8>();
        std::string s(reinterpret_cast<const char*>(p_), n);
        p_ += n;
        return s;
    }
    bool done() const { return p_ == end_; }

  private:
    const unsigned char* p_;
    const unsigned char* end_;
};

// Where the recorded server ticked entities (ServerLevel.tick: inEntityTickingRange): in the
// chunks within its simulation distance of the one player, and in force-loaded chunks.
struct Ticking {
    i32 cx, cz, distance;
    struct Rect {
        i32 x0, z0, x1, z1;
    };
    std::vector<Rect> forced;
    // (The sixth form.) Where the one player stood - on its feet, its eyes 1.62 up: what an orb follows.
    bool has_bot = false;
    double bot[3] = {0, 0, 0};
    bool at(double x, double z) const {
        const i32 x_chunk = static_cast<i32>(std::floor(x)) >> 4, z_chunk = static_cast<i32>(std::floor(z)) >> 4;
        if (std::max(std::abs(x_chunk - cx), std::abs(z_chunk - cz)) <= distance) return true;
        for (const Rect& r : forced)
            if (x_chunk >= r.x0 && x_chunk <= r.x1 && z_chunk >= r.z0 && z_chunk <= r.z1) return true;
        return false;
    }
};

inline std::vector<Scenario> load_vectors(Ticking& ticking, std::span<const unsigned char> vectors) {
    VectorReader r(vectors.data(), vectors.size());
    std::vector<Scenario> out;
    const bool seventh = std::memcmp(vectors.data(), "PHYSVEC7", 8) == 0;
    const bool sixth = seventh || std::memcmp(vectors.data(), "PHYSVEC6", 8) == 0;
    const bool fifth = sixth || std::memcmp(vectors.data(), "PHYSVEC5", 8) == 0;
    const bool fourth = fifth || std::memcmp(vectors.data(), "PHYSVEC4", 8) == 0;
    const bool third = fourth || std::memcmp(vectors.data(), "PHYSVEC3", 8) == 0;
    const bool second = third || std::memcmp(vectors.data(), "PHYSVEC2", 8) == 0;
    if (!second && std::memcmp(vectors.data(), "PHYSVEC1", 8) != 0) std::abort();
    for (int i = 0; i < 8; ++i) r.get<u8>();
    ticking.cx = r.get<i32>(), ticking.cz = r.get<i32>(), ticking.distance = r.get<i32>();
    for (u32 n = r.get<u32>(); n > 0; --n) {
        Ticking::Rect rect;
        rect.x0 = r.get<i32>(), rect.z0 = r.get<i32>(), rect.x1 = r.get<i32>(), rect.z1 = r.get<i32>();
        ticking.forced.push_back(rect);
    }
    if (sixth) {
        ticking.has_bot = true;
        for (double& v : ticking.bot) v = r.get<double>();
    }
    const u32 count = r.get<u32>();
    for (u32 i = 0; i < count; ++i) {
        Scenario s;
        s.name = r.str();
        s.kind = static_cast<Kind>(r.get<u8>());
        s.on_ground = r.get<u8>() != 0;
        s.step_height = r.get<double>();
        static constexpr u32 kTypes[] = {entity_type::kItem, entity_type::kTnt, entity_type::kArmorStand, entity_type::kPig,
                                         entity_type::kFallingBlock};
        if (second) {
            const std::string type = r.str();
            s.type = entity_type::kCount;
            for (u32 t = 0; t < entity_type::kCount; ++t)
                if (type == entity_type::kNames[t]) s.type = t;
            if (s.type == entity_type::kCount) std::abort();
            s.fireproof = r.get<u8>() != 0;
            s.burns = true;
            // (An armor stand lives, and is hurt its own way - ArmorStand.hurtServer, which is the game's.)
            s.lives = fourth && entity_type::kInfo[s.type].living && s.type != entity_type::kArmorStand;
            for (u32 n = third ? r.get<u8>() : 0; n > 0; --n) {
                std::string name = r.str();
                s.attributes.emplace_back(std::move(name), r.get<double>());
            }
            for (u32 n = fifth ? r.get<u8>() : 0; n > 0; --n) {
                // One of an effect it has already lies under the one before it (hidden_effect).
                const std::string name = r.str();
                entity::Effect e;
                e.effect = entity::fx::kCount;
                for (u32 id = 0; id < entity::fx::kCount; ++id)
                    if (entity::fx::kInfo[id].name == name) e.effect = static_cast<u8>(id);
                if (e.effect == entity::fx::kCount) std::abort();
                e.amplifier = r.get<u8>();
                e.duration = r.get<i32>();
                const auto have = std::find_if(s.effects.begin(), s.effects.end(),
                                               [&](const entity::Active& a) { return a.now.effect == e.effect; });
                if (have == s.effects.end())
                    s.effects.push_back({e, {}});
                else
                    have->hidden.push_back(e);
            }
        } else {
            s.type = kTypes[static_cast<u32>(s.kind)];
        }
        for (u32 n = r.get<u32>(); n > 0; --n) {
            BlockAtPos b;
            b.x = r.get<i32>(), b.y = r.get<i32>(), b.z = r.get<i32>();
            b.block = r.str();
            s.blocks.push_back(std::move(b));
        }
        for (u32 n = r.get<u32>(); n > 0; --n) {
            Event e;
            e.tick = r.get<u32>();
            e.block.x = r.get<i32>(), e.block.y = r.get<i32>(), e.block.z = r.get<i32>();
            e.block.block = r.str();
            s.events.push_back(std::move(e));
        }
        for (u32 n = r.get<u32>(); n > 0; --n) {
            Entity e;
            e.id = r.get<i32>();
            for (u32 k = r.get<u32>(); k > 0; --k) {
                State st;
                const u8 flags = r.get<u8>();
                st.on_ground = flags & 1, st.gone = flags & 2;
                st.fuse = r.get<i32>();
                for (double& v : st.pos) v = r.get<double>();
                for (double& v : st.vel) v = r.get<double>();
                st.fall = r.get<double>();
                if (second) st.fire = r.get<i16>(), st.health = r.get<i16>();
                if (fourth)
                    st.life = r.get<float>(), st.air = r.get<i16>(), st.hurt_time = r.get<i16>(), st.death_time = r.get<i16>();
                if (seventh) {
                    st.rot[0] = r.get<float>(), st.rot[1] = r.get<float>();
                    st.in_ground = r.get<u8>() != 0, st.shake = r.get<u8>(), st.arrow_life = r.get<i16>();
                }
                e.states.push_back(st);
            }
            s.entities.push_back(std::move(e));
        }
        out.push_back(std::move(s));
    }
    if (!r.done()) std::abort();
    return out;
}

inline void put(world::Dimension& dim, const BlockAtPos& b) {
    dim.ticking(b.x >> 4, b.z >> 4);
    const world::BlockState s = state_of(b.block);
    if (dim.block(b.x, b.y, b.z) != s) {
        ASSERT_TRUE(dim.set_block(b.x, b.y, b.z, s)) << b.block;
    }
}

inline u64 bits(double v) { return std::bit_cast<u64>(v); }
// The same double - but for the sign of a zero, which a recording does not have: what /data get prints went through
// DoubleTag.valueOf, and that hands out one zero for both.
inline bool same_double(double here, double recorded) { return bits(here) == bits(recorded) || (here == 0.0 && recorded == 0.0); }

}  // namespace recording
