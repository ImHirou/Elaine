// SPDX-License-Identifier: GPL-3.0-or-later
// `trial_spawner/`: TrialSpawnerConfig.DIRECT_CODEC. (Its loot tables are keys: whether there is one of that name is asked when
// it is drawn from, of the packs there are then.)
#include <yyjson.h>

#include <memory>
#include <string>
#include <utility>

#include "server/blocks/trial_config.hpp"
#include "server/packs/int_provider.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

void read_trial_spawners(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "trial_spawner";
    if (!r.wants(kFolder)) return;
    Allowance& may = r.files.may();
    const Numbers::Of& numbers = r.numbers.of(kFolder);
    auto made = std::make_shared<TrialConfigs>();
    if (!may.keep(numbers.count() * sizeof(TrialConfigs::One))) return;
    made->all.resize(numbers.count());
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record in(r, e, why);
        TrialConfig its;
        its.spawn_range = in.whole_or("spawn_range", its.spawn_range, 1, 128);
        its.total_mobs = in.number_or("total_mobs", its.total_mobs, 0.0f);
        its.simultaneous_mobs = in.number_or("simultaneous_mobs", its.simultaneous_mobs, 0.0f);
        its.total_added = in.number_or("total_mobs_added_per_player", its.total_added, 0.0f);
        its.simultaneous_added = in.number_or("simultaneous_mobs_added_per_player", its.simultaneous_added, 0.0f);
        its.ticks_between_spawn = in.whole_or("ticks_between_spawn", its.ticks_between_spawn, 0);
        if (in.has("spawn_potentials")) {
            const std::vector<i32> weights = read_weighted(
                in, "spawn_potentials",
                [&](Record& one, Record::Both data) {
                    WeightedSpawn& spawn = its.potentials.emplace_back();
                    bool whole = false;
                    if (!read_spawn_data(data.tag, spawn.data, &whole) || !whole) one.no("What it spawns is no spawn data");
                    if (!may.keep(sizeof spawn + spawn.data.entity.size())) one.no("there is more of it than is kept");
                },
                true);
            for (usize i = 0; in.good() && i < weights.size(); ++i) its.potentials[i].weight = weights[i];
        }
        if (in.has("loot_tables_to_eject")) {
            its.eject.clear();
            const std::vector<i32> weights = read_weighted(
                in, "loot_tables_to_eject",
                [&](Record& one, Record::Both data) {
                    WeightedTable& table = its.eject.emplace_back();
                    if (!Record::is_id(data.json, table.table)) one.no("Not a valid resource location: data");
                    if (!may.keep(sizeof table + table.table.size())) one.no("there is more of it than is kept");
                },
                true);
            for (usize i = 0; in.good() && i < weights.size(); ++i) its.eject[i].weight = weights[i];
        }
        its.ominous_items = in.id_or("items_to_drop_when_ominous", its.ominous_items);
        if (!in.good()) return false;
        made->all[numbers.find(e.id)].config = std::move(its);
        return true;
    });
    for (u32 n = 0; n < made->all.size(); ++n) made->all[n].name = numbers.name(n);
    for (u32 n = 0; n < made->all.size(); ++n)
        if (!made->all[n].name.empty()) made->by_name.emplace(made->all[n].name, n);
    out.trials = std::move(made);
}

}  // namespace server::packs
