#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The libraries of a Linux binary that is given to others, as static ones: .cache/static/{include,lib}. A server that is
# linked to the distribution's own starts on that distribution only (libcrypto.so.4, libstdc++ of GCC 16, liburing); one that
# has them inside asks for glibc alone. The build that uses them is tools/release/build.sh; every other build has the system's.
#
#     tools/release/static_libs.sh        # some two minutes; nothing where it is done already
#
# Released sources, by sha256. A new version: its line in `libs`, and the notes of docs/versioning.md hold.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
out=$(readlink -m "$root/.cache/static")
libs=(
    "liburing-2.15.tar.gz 8d052f2622dcb3678cbaee5ff582a87572672a6c0a56533cdda5b65cb636120a https://github.com/axboe/liburing/archive/refs/tags/liburing-2.15.tar.gz"
    "libdeflate-1.26.tar.gz 125856d4656e0feab660f94842f835923410c9281fedbcee64598c918da42b5a https://github.com/ebiggers/libdeflate/releases/download/v1.26/libdeflate-1.26.tar.gz"
    "yyjson-0.13.0.tar.gz 34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz"
    "openssl-4.1.1.tar.gz cb6a1080edd2f71fd0cf785d57df479fe67998aa166151f407cb50e50db8fc62 https://github.com/openssl/openssl/releases/download/openssl-4.1.1/openssl-4.1.1.tar.gz"
    "curl-8.24.0.tar.xz fc2186817a3966cc99567da5d7284bcd5ed0538d654a634f666ebeeeebe4b174 https://github.com/curl/curl/releases/download/curl-8_24_0/curl-8.24.0.tar.xz"
)
stamp=$(cat "$0" | sha256sum)
[ -f "$out/made" ] && [ "$(cat "$out/made")" = "$stamp" ] && { echo "static libraries: $out is up to date"; exit 0; }

jobs=${JOBS:-4}
mkdir -p "$out/pkg"
work=$(mktemp -d "$out/work.XXXX")
trap 'rm -rf "$work"' EXIT
for lib in "${libs[@]}"; do
    read -r file sha url <<<"$lib"
    [ -f "$out/pkg/$file" ] || curl -fsSL --retry 3 -o "$out/pkg/$file" "$url"
    echo "$sha  $out/pkg/$file" | sha256sum -c --quiet - || { echo "$file is not what its sha256 says" >&2; exit 1; }
    mkdir "$work/${file%%-*}"
    tar -xf "$out/pkg/$file" -C "$work/${file%%-*}" --strip-components=1
done
rm -rf "$out/include" "$out/lib" "$out/made"

quiet() { "$@" >"$work/log" 2>&1 || { tail -40 "$work/log"; echo "failed: $*" >&2; exit 1; }; }
with_cmake() {  # <library> [-D...]
    quiet cmake -S "$work/$1" -B "$work/$1/b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$out" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_PREFIX_PATH="$out" -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DBUILD_SHARED_LIBS=OFF "${@:2}"
    quiet cmake --build "$work/$1/b" -j "$jobs"
    quiet cmake --install "$work/$1/b"
}

cd "$work/liburing"
quiet ./configure --prefix="$out" --libdir="$out/lib"
quiet make -C src -j "$jobs" ENABLE_SHARED=0 liburing.a
quiet make -C src ENABLE_SHARED=0 install
quiet make liburing.pc
mkdir -p "$out/lib/pkgconfig"
cp liburing.pc "$out/lib/pkgconfig/"
with_cmake libdeflate -DLIBDEFLATE_BUILD_SHARED_LIB=OFF -DLIBDEFLATE_BUILD_GZIP=OFF
with_cmake yyjson

# --openssldir: where Debian, Ubuntu and Arch keep the certificates that Mojang's is held against; on another system
# SSL_CERT_FILE says where (CURL_CA_FALLBACK: curl asks OpenSSL for the place, and has none of its own).
cd "$work/openssl"
quiet ./Configure linux-x86_64 --prefix="$out" --libdir=lib --openssldir=/etc/ssl no-shared no-module no-tests no-docs no-apps
# (MODULESDIR: it stands in the library, and would be a folder of whoever built it.)
quiet make -j "$jobs" MODULESDIR=/usr/lib/ossl-modules
quiet make install_dev
with_cmake curl -DOPENSSL_ROOT_DIR="$out" -DOPENSSL_USE_STATIC_LIBS=ON -DBUILD_CURL_EXE=OFF -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF \
    -DENABLE_CURL_MANUAL=OFF -DBUILD_TESTING=OFF -DHTTP_ONLY=ON -DCURL_CA_BUNDLE=none -DCURL_CA_PATH=none -DCURL_CA_FALLBACK=ON -DCURL_USE_LIBPSL=OFF \
    -DCURL_USE_LIBSSH2=OFF -DUSE_LIBIDN2=OFF -DUSE_NGHTTP2=OFF -DCURL_ZLIB=OFF -DCURL_BROTLI=OFF -DCURL_ZSTD=OFF -DCURL_DISABLE_LDAP=ON

echo "$stamp" >"$out/made"
echo "static libraries: $(ls "$out"/lib/*.a | xargs -n1 basename | tr '\n' ' ')"
