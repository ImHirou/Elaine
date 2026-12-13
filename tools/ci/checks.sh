#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The checks that need no build: licence headers, formatting, the generated tables against their
# lock, the blocks roadmap. CI runs this; run it yourself before a pull request.
set -uo pipefail
cd "$(dirname "$0")/../.."
fail=0

# Every source file we write says what its licence is. (JSON has no comments; Markdown is prose.)
while IFS= read -r f; do
    head -n 3 "$f" | grep -q 'SPDX-License-Identifier: GPL-3.0-or-later' || {
        echo "no SPDX-License-Identifier in its first lines: $f"
        fail=1
    }
done < <(git ls-files -- '*.cpp' '*.hpp' '*.inl' '*.py' '*.java' '*.sh' '*.ps1' '*.rc' '*.cmake' 'CMakeLists.txt')

# A PowerShell script is ASCII: Windows PowerShell reads one without a byte order mark in the machine's
# code page, and a letter outside ASCII is then whatever that page makes of its bytes.
while IFS= read -r f; do
    LC_ALL=C grep -q '[^[:print:][:space:]]' "$f" && {
        echo "not ASCII: $f"
        fail=1
    }
done < <(git ls-files -- '*.ps1')

# Formatting: everything but src/proto/gen, where current.hpp is laid out by hand and the rest is generated.
if command -v clang-format >/dev/null; then
    git ls-files -z -- '*.cpp' '*.hpp' '*.inl' ':!src/proto/gen' | xargs -0 clang-format --dry-run --Werror || {
        echo "formatting: run clang-format -i on the files above ($(clang-format --version))"
        fail=1
    }
else
    echo "clang-format is not installed: formatting not checked"
    fail=1
fi

python3 tools/mcgen/mcgen.py check || fail=1

# The roadmap - docs/blocks-roadmap.md, README.md's table, site/roadmap.html's lists - and the site's lists of
# blocks, items and commands are generated from the jar and tools/mcgen/site_areas.py: they need the cache
# `mcgen.py setup` leaves.
python3 tools/mcgen/roadmap.py --check || {
    echo "the roadmap or the site's lists are stale: python3 tools/mcgen/roadmap.py"
    fail=1
}

[ $fail -eq 0 ] && echo "checks: all good"
exit $fail
