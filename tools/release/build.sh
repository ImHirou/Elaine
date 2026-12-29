#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# What a release gives out, of one Minecraft version: build/binaries/<Minecraft version>/elaine and elaine.exe, and in
# build/release-files/ the two archives that are uploaded (docs/versioning.md, "Making a release").
#
#     tools/release/build.sh [<tree>] [linux|windows|pack ...]     # the tree: this one, or a worktree of mc/<version>; all three
#
# The Linux one has its libraries inside (tools/release/static_libs.sh) and asks for glibc 2.38 and a kernel of 6.0; the
# Windows one is the windows-cross preset's. JOBS (4): how many compilers at once.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
tree=$root
[ $# -gt 0 ] && [ -d "$1" ] && { tree=$(cd "$1" && pwd); shift; }
[ $# -gt 0 ] || set -- linux windows pack
jobs=${JOBS:-4}
static=$(readlink -m "$root/.cache/static")
minecraft=$(sed -n 's/^DEFAULT_VERSION = "\(.*\)"$/\1/p' "$tree/tools/mcgen/mcgen.py")
version=$(sed -n 's/^project([a-z]* VERSION \([0-9.]*\) .*/\1/p' "$tree/CMakeLists.txt")
out=$root/build/binaries/$minecraft
files=$root/build/release-files
mkdir -p "$out" "$files"
cd "$tree"
# (OpenSSL's macros put __FILE__ into the program: src/..., and not where the tree lies.)
flags=-fmacro-prefix-map=$tree/=

# A folder of the machine it was built on is nobody's to read in a file that is given away.
no_place_of_ours() {
    if grep -aqF -e "$root" -e "$HOME/" "$1"; then echo "$1 names a folder of this machine: strings -a $1 | grep $HOME" >&2; exit 1; fi
}

linux() {
    "$root/tools/release/static_libs.sh"
    PKG_CONFIG_PATH=$static/lib/pkgconfig cmake --preset release -B build/release-static -DCMAKE_PREFIX_PATH="$static" \
        -DOPENSSL_ROOT_DIR="$static" -DOPENSSL_USE_STATIC_LIBS=ON -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_EXE_LINKER_FLAGS="-static-libstdc++ -static-libgcc" >/dev/null
    cmake --build build/release-static --target server_exe -j "$jobs"
    # nothing but glibc, and none newer than what is promised
    local needs newest
    needs=$(objdump -p build/release-static/elaine | awk '/NEEDED/ {print $2}' | grep -vE '^(libc|libm|ld-linux-x86-64)\.so\.[0-9]+$' || true)
    newest=$(objdump -T build/release-static/elaine | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -1)
    [ -z "$needs" ] || { echo "the binary needs $needs" >&2; exit 1; }
    [ "$(printf '%s\n' GLIBC_2.38 "$newest" | sort -V | tail -1)" = GLIBC_2.38 ] || { echo "the binary needs $newest" >&2; exit 1; }
    [ "$(build/release-static/elaine --version)" = "elaine $version+$minecraft" ] || { echo "the binary is another version" >&2; exit 1; }
    no_place_of_ours build/release-static/elaine
    install -m755 build/release-static/elaine "$out/elaine"
}

windows() {
    cmake --preset windows-cross -DCMAKE_CXX_FLAGS="$flags" >/dev/null
    cmake --build --preset windows-cross --target server_exe -j "$jobs"
    "$tree/tools/cross/check_exe.py" build/windows-cross/elaine.exe
    no_place_of_ours build/windows-cross/elaine.exe
    install -m755 build/windows-cross/elaine.exe "$out/elaine.exe"
}

pack() {
    local work name
    work=$(mktemp -d)
    name=elaine-$version-$minecraft
    for system in linux windows; do
        local dir=$work/$name-$system-x86_64
        mkdir "$dir"
        cp LICENSE PLUGIN-EXCEPTION "$dir/"
        "$root/tools/release/notices.sh" "$system" >"$dir/THIRD-PARTY.txt"
    done
    cp "$out/elaine" "$work/$name-linux-x86_64/"
    cp "$out/elaine.exe" "$work/$name-windows-x86_64/"
    tar -C "$work" --owner=0 --group=0 -czf "$files/$name-linux-x86_64.tar.gz" "$name-linux-x86_64"
    rm -f "$files/$name-windows-x86_64.zip"
    (cd "$work" && python3 -m zipfile -c "$files/$name-windows-x86_64.zip" "$name-windows-x86_64/")
    rm -r "$work"
    ls -l "$files/$name"-*
}

for part in "$@"; do "$part"; done
