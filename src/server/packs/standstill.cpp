// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/standstill.hpp"

#include <bit>
#include <utility>

#include "proto/live.hpp"
#include "server/dimensions.hpp"
#include "world/chunk.hpp"

namespace server {

Standstill::Standstill(FloorEnd& floor, u32 others, base::Workers* workers, u64 span_ns) : floor_(floor) {
    const auto one_left = [&] {
        for (u32 left = others; left != 0; left &= left - 1)
            if (floor.has_left(static_cast<u32>(std::countr_zero(left)))) return true;
        return false;
    };
    const u64 until = base::now_ns() + span_ns;
    if (one_left()) return;
    missing = floor.have_all_stand_by(others, until);
    if (missing != 0) {  // (nobody stands any more)
        came = one_left() ? kStops : kLate;
        return;
    }
    const u64 now = base::now_ns();
    if (workers && !workers->stand(now < until ? until - now : 0)) {
        floor.let_all_go_on();
        came = kAtIt;
        return;
    }
    workers_ = workers;
    came = kAll;
}

Standstill::~Standstill() {
    if (came != kAll) return;
    if (workers_) workers_->go_on();
    floor_.let_all_go_on();
}

void packs::InForce::put(std::shared_ptr<const base::LiveRows> rows) {
    if (!changes(rows)) return;
    if (rows)
        for ([[maybe_unused]] const base::LivePatch& p : rows->patches())
            DCHECK(!proto::gen::read_by_the_hub(p.at) && !of_the_dimensions(p.at));
    if (started_ && !std::exchange(kept_, true)) world::keep_start_tables();
    world::StateTablesChange chunks;
    tables_.undo();
    rows_ = std::move(rows);  // (whoever has the library before still holds what these were)
    if (rows_) tables_.apply(rows_->patches());
    chunks.done();
}
void packs::InForce::started() {
    started_ = true;
    world::start_tables.biomes = proto::gen::tag::biome::kRows;
}

}  // namespace server
