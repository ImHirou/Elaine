// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/tests/plan.hpp"

#include <algorithm>
#include <string>
#include <unordered_map>

namespace server {

std::vector<TestBatch> batches_of(const std::vector<PlannedTest>& tests, usize most) {
    // "Collectors.groupingBy(info -> new BatchKey(...))", whose order is that of two addresses in vanilla, and here that in which
    // they come; then Lists.partition.
    std::vector<TestBatch> out;
    std::vector<std::vector<PlannedTest>> groups;
    std::unordered_map<std::string, usize> by_key;
    for (const PlannedTest& t : tests) {
        const auto [at, first] = by_key.try_emplace(std::to_string(t.dimension) + " " + t.test->batch, groups.size());
        if (first) groups.emplace_back();
        groups[at->second].push_back(t);
    }
    for (const std::vector<PlannedTest>& of : groups)
        for (usize from = 0; from < of.size(); from += most)
            out.push_back({{of.begin() + static_cast<std::ptrdiff_t>(from),
                            of.begin() + static_cast<std::ptrdiff_t>(std::min(of.size(), from + most))},
                           static_cast<i32>(from / most)});
    return out;
}

}  // namespace server
