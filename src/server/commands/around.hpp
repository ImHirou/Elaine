// SPDX-License-Identifier: GPL-3.0-or-later
// Where a selector looks, for one source: EntitySelectorParser.getSelector's position, box and distance, and
// createRotationPredicate. Asked of whoever is in a world (Game::select) and of who is no more in one (Game::gone_self).
#pragma once

#include <algorithm>

#include "proto/entity_codec.hpp"
#include "server/commands/command.hpp"
#include "world/collide.hpp"

namespace server {

struct Around {
    // The point distances are taken from: the source's, or the selector's own x, y, z.
    double at[3];
    // dx/dy/dz make a box from that point, a largest distance one around it; an entity is in it if its own box touches it.
    bool boxed = false;
    world::Aabb box{};
    const cmd::Range* distance = nullptr;

    Around(const cmd::Selector& sel, const cmd::Source& source)
        : at{sel.has_pos[0] ? sel.pos[0] : source.x, sel.has_pos[1] ? sel.pos[1] : source.y,
             sel.has_pos[2] ? sel.pos[2] : source.z} {
        double lo[3], hi[3];
        if (sel.has_delta[0] || sel.has_delta[1] || sel.has_delta[2]) {
            boxed = true;
            for (u32 a = 0; a < 3; ++a) {
                const double d = sel.has_delta[a] ? sel.delta[a] : 0.0;
                lo[a] = at[a] + std::min(d, 0.0);
                hi[a] = at[a] + std::max(d, 0.0) + 1.0;
            }
        } else if (sel.has_distance && sel.distance.has_max) {
            boxed = true;
            for (u32 a = 0; a < 3; ++a) {
                lo[a] = at[a] - sel.distance.max;
                hi[a] = at[a] + sel.distance.max + 1.0;
            }
        }
        if (boxed) box = {{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
        if (sel.has_distance) distance = &sel.distance;
    }

    // Is who stands at x, y, z where it looks? `its`: a function that says what box that one has.
    template <class F>
    bool has(double x, double y, double z, F&& its) const {
        // AABB.intersects(entity.getBoundingBox()): of a calf a calf's, of who sneaks or sleeps that pose's
        if (boxed && !world::intersects(box, its())) return false;
        if (!distance) return true;
        const double dx = x - at[0], dy = y - at[1], dz = z - at[2];  // MinMaxBounds.Doubles.matchesSqr
        const double d2 = dx * dx + dy * dy + dz * dz;
        return !(distance->has_min && distance->min * distance->min > d2) &&
               !(distance->has_max && distance->max * distance->max < d2);
    }
};

inline bool turned_within(const cmd::Range& range, float value) {  // createRotationPredicate
    const float min = proto::wrap_degrees(range.has_min ? static_cast<float>(range.min) : 0.0f);
    const float max = proto::wrap_degrees(range.has_max ? static_cast<float>(range.max) : 359.0f);
    const float v = proto::wrap_degrees(value);
    return min > max ? v >= min || v <= max : v >= min && v <= max;
}

}  // namespace server
