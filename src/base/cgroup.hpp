// SPDX-License-Identifier: GPL-3.0-or-later
// What the kernel's files say of the control group a process is in: how many processors it has a share of. Of the second
// version of them (Documentation/admin-guide/cgroup-v2.rst), which a system with a kernel new enough for this server has as a
// rule; a quota of the first (cpu.cfs_quota_us) is not seen.
//
// Text in, numbers out: who reads the files is platform_linux.cpp (usable_processors).
#pragma once

#include <charconv>
#include <string_view>

#include "base/types.hpp"

namespace base::cgroup {

// /proc/self/cgroup, a line a hierarchy: where in the one of the second version - number 0, which names no controllers - the
// process is, "/system.slice/server.service"; "" at its root, and where there is none.
constexpr std::string_view path_of(std::string_view lines) {
    while (!lines.empty()) {
        const usize end = lines.find('\n');
        std::string_view line = lines.substr(0, end);
        lines.remove_prefix(end == std::string_view::npos ? lines.size() : end + 1);
        if (!line.starts_with("0::/")) continue;
        line.remove_prefix(3);
        while (line.ends_with('/')) line.remove_suffix(1);
        return line;
    }
    return {};
}

// A group's cpu.max, "<microseconds> <of so many>": how many processors that keeps busy, a part of one as a whole one.
// 0: no limit ("max 100000") - or not what the file says.
inline u32 processors_of(std::string_view cpu_max) {
    u64 quota = 0, period = 0;
    const char *const begin = cpu_max.data(), *const end = begin + cpu_max.size();
    const auto [space, error] = std::from_chars(begin, end, quota);
    if (error != std::errc{} || space == end || *space != ' ') return 0;
    if (std::from_chars(space + 1, end, period).ec != std::errc{} || quota == 0 || period == 0) return 0;
    const u64 whole = quota / period + (quota % period != 0);
    return whole > 0xFFFF ? 0xFFFF : static_cast<u32>(whole);
}

}  // namespace base::cgroup
