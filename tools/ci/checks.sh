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

# One for each thread (docs/conventions/dimensions.md): a variable outside every object - function-local `static`, or at
# namespace scope - that is written after start-up is `thread_local`, or a member. What is left is listed here, with why. (A
# LIVE_TABLE is written by base::LiveTables alone, before there is another thread or while all of them stand:
# docs/conventions/data-packs.md, "Four ways to keep a table".)
python3 - <<'EOF' || fail=1
import re, subprocess, sys
allowed = {  # file: variables
    "src/base/log.cpp": {"g_level"},                   # an atomic, shared on purpose: the log level
    # set once before any thread, read by the signal handler: the flag, and whom to wake when it is set
    "src/base/platform_linux.cpp": {"g_stop", "g_rung", "g_rung_ctx"},
    "src/base/platform_win.cpp": {"g_stop", "g_rung", "g_rung_ctx", "_dowildcard"},  # the same; and the C runtime's, read before main
    "src/main.cpp": {"g_stop"},                        # an atomic, shared on purpose: the stop request
    "src/proto/frame.cpp": {"deflate_level"},          # set once before any thread: the option network.compression_level
    "src/proto/registries.cpp": {"said"},              # an atomic, shared on purpose: said once, by whichever thread finds it
    "src/server/blocks/trial_config.cpp": {"configs"},  # set once before any thread: the trial spawners' configs of the data packs
    "src/server/packs/of_the_start.cpp": {"start"},    # the same: what the data packs say of what is read once and names tags
    "src/server/tests/registry.cpp": {"all"},          # set once before any thread: the tests of the data packs
    # written as a LIVE_TABLE is, and in the same moment (server/packs/standstill.cpp): of which states of blocks the tables have come
    # to say something else, and what they said when the server started, for generation. `start_tables` points at the latter.
    "src/world/chunk.cpp": {"state_tables", "connect", "wall_above", "biomes"},
    # set once, by the first item::Patches (a thread-safe static)
    "src/text/component.cpp": {"item_components", "dialogs", "compilers"},
}
skip = r"(?:constexpr|const|consteval|constinit|thread_local|extern|using|namespace|template|typedef|struct|class|enum|union|friend|return|goto|case|default|public|private|protected|static_assert|alignas|LIVE_TABLE|\[\[)"
# A declaration: nothing in parentheses before its first ; = { (which would make it a function).
local = re.compile(r"^\s+static\s+(?!(?:inline\s+)?" + skip + r"\b)(?:inline\s+)?[^()=;{}]*?\b(\w+)\s*(?:\[[^\]]*\])*\s*(?:;|=|\{)")
outer = re.compile(r"^(?!(?:static\s+)?(?:inline\s+)?" + skip + r"\b)(?:static\s+)?(?:inline\s+)?[A-Za-z_][\w:<>, *&]*?[\s*&]\**(\w+)\s*(?:\[[^\]]*\])*\s*(?:;|=[^=]|\{)")
constant = re.compile(r"\bconst\s+\w+\s*(?:=|;|\{|\[)")  # T* const p
files = subprocess.run(["git", "ls-files", "--", "src/*.cpp", "src/*.hpp", "src/*.inl", ":!src/proto/gen"],
                       capture_output=True, text=True, check=True).stdout.split()
bad = 0
for f in files:
    if f.endswith("_members.inl"):  # (members of a class, included inside it)
        continue
    for n, line in enumerate(open(f, encoding="utf-8"), 1):
        code = line.split("//")[0]
        m = local.search(code) or outer.search(code)
        if m and not constant.search(code) and m.group(1) not in allowed.get(f, ()):
            print(f"{f}:{n}: a static or a global that is not thread_local: {line.strip()}")
            bad = 1
sys.exit(bad)
EOF

python3 tools/mcgen/mcgen.py check || fail=1

# Who reads the tables that a data pack may change (docs/conventions/data-packs.md, "Who may read what"): the games, the workers and
# who starts the server. They stand while the tables are changed; no other thread does, so none of the others names one of them, nor what
# would bring it there.
python3 - <<'EOF' || fail=1
import re, subprocess, sys
others = ["src/net", "src/crypto", "src/server/login", *(f"src/server/{name}.{end}" for end in ("cpp", "hpp")
          for name in ("hub", "console", "remote_console", "access", "names", "profiles"))]
lock = next(line for line in open("src/proto/gen/current.hpp") if "PROTO_GEN_LIVE_TABLES_INC" in line).split('"')[1]
tables, space = set(), ""
for line in open(f"src/{lock}"):
    if m := re.match(r"namespace proto::gen(?:::([\w:]+))? \{", line):
        space = (m.group(1) or "gen").split("::")[-1]
    elif m := re.match(r"LIVE_TABLE constinit [^=]*?\b(k\w+)(?:\[|\{)", line):
        tables.add(rf"\b{space}::{m.group(1)}\b")
if len(tables) < 40:
    sys.exit(f"checks: {lock} has {len(tables)} tables: this check does not know how it is written any more")
named = re.compile("|".join(sorted(tables)) + r'|#include "(?:world/block|world/dimension|item/|phys/|ai/)')
bad = 0
for f in subprocess.run(["git", "ls-files", "--", *others], capture_output=True, text=True, check=True).stdout.split():
    for n, line in enumerate(open(f, encoding="utf-8"), 1):
        if named.search(line.split("//")[0]):
            print(f"{f}:{n}: a thread that does not stand while data packs change the tables is to read none: {line.strip()}")
            bad = 1
sys.exit(bad)
EOF

# Every option of the server's own (src/server/options.cpp: kRows) stands in its manual.
grep -oE '\{"[a-z_]+(\.[a-z_]+)+", FIELD' src/server/options.cpp | sed -E 's/^\{"(.*)", FIELD$/\1/' | while IFS= read -r option; do
    grep -qF "| \`$option\` |" docs/config.md || echo "docs/config.md has no line for the option $option"
done | grep . && fail=1

# The roadmap - docs/blocks-roadmap.md, README.md's Roadmap, site/roadmap.html's lists - and the site's lists of
# items and commands are generated from the jar and tools/mcgen/site_areas.py: they need the cache
# `mcgen.py setup` leaves.
python3 tools/mcgen/roadmap.py --check || {
    echo "the roadmap or the site's lists are stale: python3 tools/mcgen/roadmap.py"
    fail=1
}

[ $fail -eq 0 ] && echo "checks: all good"
exit $fail
