// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/standstill.hpp"

#include <bit>

namespace server {

Standstill while_all_stand(FloorEnd& floor, u32 others, u32 hangs, base::Workers* workers, void (*change)(void*), void* with) {
    const auto one_left = [&] {
        for (u32 left = others; left != 0; left &= left - 1)
            if (floor.has_left(static_cast<u32>(std::countr_zero(left)))) return true;
        return false;
    };
    if (one_left()) return Standstill::kStops;
    // (One that leaves as it is asked is not among those that stand.)
    if (floor.reach_all(others, hangs) != others) return one_left() ? Standstill::kStops : Standstill::kNotNow;
    if (workers && !workers->stand(FloorEnd::kPatienceNs)) return Standstill::kNotNow;
    change(with);
    if (workers) workers->go_on();
    return Standstill::kDone;
}

}  // namespace server
