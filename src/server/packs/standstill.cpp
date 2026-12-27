// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/standstill.hpp"

#include <bit>

namespace server {

Standstill while_all_stand(FloorEnd& floor, u32 others, u32 hangs, base::Workers* workers, bool in_a_line, void (*change)(void*),
                           void* with) {
    const auto any = [&](bool (FloorEnd::*of)(u32) const) {
        for (u32 left = others; left != 0; left &= left - 1)
            if ((floor.*of)(static_cast<u32>(std::countr_zero(left)))) return true;
        return false;
    };
    if (any(&FloorEnd::has_left)) return Standstill::kStops;
    // (One that leaves as it is asked is not among those that stand.)
    if (floor.reach_all(others, hangs) != others) return any(&FloorEnd::has_left) ? Standstill::kStops : Standstill::kNotNow;
    if (!in_a_line && any(&FloorEnd::stands_in_a_run)) return Standstill::kInALine;
    if (workers && !workers->stand(FloorEnd::kPatienceNs)) return Standstill::kNotNow;
    change(with);
    if (workers) workers->go_on();
    return Standstill::kDone;
}

}  // namespace server
