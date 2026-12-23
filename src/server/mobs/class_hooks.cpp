// SPDX-License-Identifier: GPL-3.0-or-later
// The hooks of a mob type, made of those of its classes as the program starts (class_hooks.hpp).
#include "server/mobs/class_hooks.hpp"

#include <cstring>

namespace server {

namespace {

constexpr usize kHookCount = sizeof(ClassHooks) / sizeof(void (*)());
constinit const ClassHooks kNone_{};

// By the class's number: its hooks, or null. (Their addresses are constants, and so are the hooks: nothing here waits for
// another file's start.)
constexpr auto kOfClass = [] {
    std::array<const ClassHooks*, mobs::kClassCount + 1> of{};
#define MOBS_HOOKS(Class) of[mobs::kClass##Class.number] = &kHooks##Class;
    MOBS_HOOKED_CLASSES(MOBS_HOOKS)
#undef MOBS_HOOKS
    return of;
}();

}  // namespace

const ClassHooks& class_hooks(u32 cls) { return kOfClass[cls] ? *kOfClass[cls] : kNone_; }

TypeHooks::TypeHooks() {
    // (Every member is a pointer to a function: the struct is so many of them.)
    static_assert(std::is_trivially_copyable_v<ClassHooks> && sizeof(ClassHooks) % sizeof(void (*)()) == 0);
    for (usize mob = 0; mob < std::size(mobs::kMobs); ++mob) {
        void (*merged[kHookCount])() = {};
        for (const unsigned char cls : mobs::kChain[mob]) {
            if (cls == mobs::kNoClass) break;
            void (*its[kHookCount])();
            std::memcpy(its, &class_hooks(cls), sizeof its);
            for (usize i = 0; i < kHookCount; ++i)
                if (!merged[i]) merged[i] = its[i];
        }
        std::memcpy(static_cast<void*>(&of[mob]), merged, sizeof merged);
    }
}
const TypeHooks kTypeHooks;
// (Addresses alone, so it is there before anything runs.)
constinit const std::array<const ClassHooks*, proto::gen::entity_type::kCount> kHooksOfType = [] {
    std::array<const ClassHooks*, proto::gen::entity_type::kCount> of{};
    for (u32 type = 0; type < of.size(); ++type)
        of[type] = &kTypeHooks.of[mobs::kMobOf[type] != mobs::kNoMob ? mobs::kMobOf[type] : std::size(mobs::kMobs)];
    return of;
}();

bool Game::sized_by_class(u32 type) { return hooks_of(type).size != nullptr; }
float Game::scale_by_class(u32 row) const {
    const auto fn = hooks_of(ents_.type[row]).scale;
    return UNLIKELY(fn != nullptr) ? fn(*this, row) : 1.0f;
}

// ServerEntity.addPairing, removePairing: "entity.startSeenByPlayer(player)", "entity.stopSeenByPlayer(player)", of the types
// whose class has a word of its own on it - which the tracker keeps a list of (entity::Tracker::sightings).
void Game::ask_who_sees() {
    for (u32 type = 0; type < proto::gen::entity_type::kCount; ++type)
        if (hooks_of(type).seen) tracker_.tell_seen_of(type);
}

void Game::tell_seen() {
    auto& seen = tracker_.sightings();
    for (usize i = 0; i < seen.size(); ++i) {
        const entity::Tracker::Sighting s = seen[i];
        const u32 pi = ents_.by_slot(s.viewer), row = ents_.by_slot(s.slot);
        if (pi >= players_.size() || row == kNone) continue;
        if (const auto fn = hooks_of(ents_.type[row]).seen) fn(*this, row, pi, s.sees);
    }
    seen.clear();
}

bool Game::sleeps_as_it_is(u32 row) const {
    const auto fn = hooks_of(ents_.type[row]).sleeps;
    return UNLIKELY(fn != nullptr) && fn(*this, row);
}

std::span<const unsigned short> Game::touching_types() {
    static const std::vector<unsigned short> made = [] {
        std::vector<unsigned short> types;
        for (u32 type = 0; type < proto::gen::entity_type::kCount; ++type)
            if (hooks_of(type).touched) types.push_back(static_cast<unsigned short>(type));
        return types;
    }();
    return made;
}

// Player.aiStep: "level().getEntities(this, isPassenger() && !getVehicle().isRemoved() ? getBoundingBox().minmax(getVehicle()
// .getBoundingBox()).inflate(1.0, 0.0, 1.0) : getBoundingBox().inflate(1.0, 0.5, 1.0))", of each "touch(entity)": playerTouch.
void Game::touch_mobs(u32 pi) {
    world::Aabb box = box_of(pi);
    const u32 on = vehicle_of(pi);
    if (UNLIKELY(on != kNone)) {
        const world::Aabb its = box_of(on);
        for (u32 a = 0; a < 3; ++a) box.min[a] = std::min(box.min[a], its.min[a]), box.max[a] = std::max(box.max[a], its.max[a]);
    }
    const double up = on != kNone ? 0.0 : 0.5;
    box = world::inflated(box, 1.0, up, 1.0);
    const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
    std::vector<entity::Handle>& near = touch_scratch_;  // (whoever fights a slime has it in reach on most ticks)
    near.clear();
    const auto look = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row != kNone && hooks_of(ents_.type[row]).touched && world::intersects(box, box_of(row)) &&
            !out_of_sections(row, box))
            near.push_back(ents_.handle(row));
    };
    const i32 x0 = push_cell_of(box.min[0] - reach), z0 = push_cell_of(box.min[2] - reach);
    const i32 x1 = push_cell_of(box.max[0] + reach), z1 = push_cell_of(box.max[2] + reach);
    push_grid_.for_each(x0, z0, x1, z1, look);
    still_grid_.for_each(x0, z0, x1, z1, look);
    for (const entity::Handle who : near)
        if (const u32 row = ents_.resolve(who); row != kNone) hooks_of(ents_.type[row]).touched(*this, row, pi);
}

}  // namespace server
