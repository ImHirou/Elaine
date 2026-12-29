#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# notices.sh <linux|windows>: the licences of the libraries that are inside a released binary, for its archive.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
static=$root/.cache/static/pkg
sysroot=$root/.cache/cross/sysroot/ucrt64/share/licenses
one() {  # <name> <its licence on stdin>
    printf '\n\n%s\n%s\n%s\n\n' "$(printf '=%.0s' {1..100})" "$1" "$(printf '=%.0s' {1..100})"
    cat
}
of_archive() { tar -xOf "$1" "$(tar -tf "$1" | grep -E "^[^/]+/$2\$")"; }

echo "This server is under the GNU General Public License, version 3 or later (LICENSE), with an exception for plugins"
echo "(PLUGIN-EXCEPTION). Its sources: https://github.com/ImHirou/Elaine. Inside the binary are these libraries, each under its own licence."
case $1 in
linux)
    of_archive "$static"/openssl-*.tar.gz LICENSE.txt | one "OpenSSL (libcrypto, libssl)"
    of_archive "$static"/curl-*.tar.xz COPYING | one "curl (libcurl)"
    of_archive "$static"/liburing-*.tar.gz LICENSE | one "liburing (taken under the MIT licence)"
    of_archive "$static"/libdeflate-*.tar.gz COPYING | one "libdeflate"
    of_archive "$static"/yyjson-*.tar.gz LICENSE | one "yyjson"
    ;;
windows)
    one "OpenSSL (libcrypto)" <"$sysroot/openssl/LICENSE"
    one "libdeflate" <"$sysroot/libdeflate/COPYING"
    one "yyjson" <"$sysroot/yyjson/LICENSE"
    runtime=$root/.cache/cross/toolchain/usr/share/licenses
    find "$runtime" -type f \( -ipath '*crt*' -o -ipath '*winpthreads*' \) | sort | while read -r f; do one "MinGW-w64: ${f#"$runtime"/}" <"$f"; done
    ;;
esac
one "libstdc++ and libgcc (GCC)" <<'TEXT'
Copyright (C) Free Software Foundation, Inc. Under the GNU General Public License, version 3 or later (LICENSE), with the
GCC Runtime Library Exception, version 3.1: https://www.gnu.org/licenses/gcc-exception-3.1.html
TEXT
