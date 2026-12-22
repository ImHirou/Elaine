// SPDX-License-Identifier: GPL-3.0-or-later
// What the operating system is asked for (base/platform.hpp), as far as a test can know the answer; and what is made of the text
// it answers in.
#include <gtest/gtest.h>

#include <algorithm>
#include <thread>

#include "base/cgroup.hpp"
#include "base/platform.hpp"

TEST(Platform, AQuotaIsSoManyProcessors) {
    using base::cgroup::processors_of;
    EXPECT_EQ(processors_of("max 100000\n"), 0u);  // none
    EXPECT_EQ(processors_of("100000 100000\n"), 1u);
    EXPECT_EQ(processors_of("150000 100000\n"), 2u);
    EXPECT_EQ(processors_of("200000 100000\n"), 2u);
    EXPECT_EQ(processors_of("200001 100000\n"), 3u);
    EXPECT_EQ(processors_of("1000 100000\n"), 1u);
    EXPECT_EQ(processors_of("400000 50000"), 8u);
    EXPECT_EQ(processors_of("18446744073709551615 1000\n"), 0xFFFFu);
    for (const char* nothing : {"", "\n", "max", "100000", "100000\n", "100000 ", "100000 max\n", "0 100000\n", "100000 0\n",
                                "-1 100000\n", " 100000 100000\n", "usage_usec 12\n", "99999999999999999999 100000\n"})
        EXPECT_EQ(processors_of(nothing), 0u) << "'" << nothing << "'";
}

TEST(Platform, AProcessIsInOneGroupOfTheSecondHierarchy) {
    using base::cgroup::path_of;
    EXPECT_EQ(path_of("0::/user.slice/user-1000.slice/session-2.scope\n"), "/user.slice/user-1000.slice/session-2.scope");
    EXPECT_EQ(path_of("0::/\n"), "");  // a container that is told of itself as the root
    EXPECT_EQ(path_of("0::/server"), "/server");
    // The first version beside it: its lines name controllers, and say nothing here.
    EXPECT_EQ(path_of("12:cpu,cpuacct:/docker/1f\n10::/no\n1:name=systemd:/docker/1f\n0::/docker/2e\n"), "/docker/2e");
    EXPECT_EQ(path_of("12:cpu,cpuacct:/docker/1f\n"), "");
    EXPECT_EQ(path_of(""), "");
}

TEST(Platform, ThereIsAProcessorToUse) {
    const u32 count = base::usable_processors();
    EXPECT_GE(count, 1u);
    EXPECT_LE(count, std::max(std::thread::hardware_concurrency(), 1u));
}
