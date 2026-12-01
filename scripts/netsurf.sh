#!/usr/bin/env bash
# Fetches NetSurf and the libraries it needs at pinned release tags, applies the zuzuOS patches,
# and cross-builds them with a newlib toolchain.
#
# usage: netsurf.sh <src-dir> <out-dir> <cross-prefix> <host-triple> <patch-dir> <cflags>
#
# <out-dir> receives prefix/ (static libraries and headers), libnetsurf.a (the NetSurf core and
# framebuffer frontend, without a main link) and res/ (files NetSurf reads at run time).
set -euo pipefail

SRC=$1
OUT=$2
CROSS=$3
HOST=$4
PATCHES=$5
CFLAGS_TARGET=$6

MAKE=${MAKE:-gmake}
GIT_BASE=https://github.com/netsurf-browser

REPOS=(
    "buildsystem release/1.10"
    "libwapcaplet release/0.4.3"
    "libparserutils release/0.2.5"
    "libhubbub release/0.3.8"
    "libdom release/0.4.2"
    "libcss release/0.9.2"
    "libnsgif release/1.0.0"
    "libnsbmp release/0.1.7"
    "libnsutils release/0.1.1"
    "libnspsl release/0.1.7"
    "libutf8proc release/2.4.0-1"
    "libnsfb release/0.2.2"
    "netsurf release/3.11"
)
ZLIB_URL=https://github.com/madler/zlib
ZLIB_TAG=v1.3.1

say() { printf '  %-7s %s\n' "$1" "$2"; }

fetch() {
    mkdir -p "$SRC"
    for entry in "${REPOS[@]}"; do
        set -- $entry
        if [ ! -d "$SRC/$1" ]; then
            say FETCH "$1 $2"
            git clone -q -c advice.detachedHead=false --depth 1 -b "$2" "$GIT_BASE/$1" "$SRC/$1"
        fi
    done
    if [ ! -d "$SRC/zlib" ]; then
        say FETCH "zlib $ZLIB_TAG"
        git clone -q -c advice.detachedHead=false --depth 1 -b "$ZLIB_TAG" "$ZLIB_URL" "$SRC/zlib"
    fi
    for p in "$PATCHES"/*.patch; do
        repo=$(basename "$p" .patch)
        if git -C "$SRC/$repo" apply --check "$p" 2>/dev/null; then
            say PATCH "$repo"
            git -C "$SRC/$repo" apply "$p"
        elif ! git -C "$SRC/$repo" apply --reverse --check "$p" 2>/dev/null; then
            echo "  ERROR   $p applies neither forward nor in reverse to $SRC/$repo" >&2
            exit 1
        fi
    done
}

PREFIX=$OUT/prefix
NSSHARED=$PREFIX/share/netsurf-buildsystem
export PKG_CONFIG_PATH=$PREFIX/lib/pkgconfig
export PKG_CONFIG_LIBDIR=$PREFIX/lib/pkgconfig

lib() {
    say NSLIB "$1"
    CFLAGS="$CFLAGS_TARGET" "$MAKE" -s -C "$SRC/$1" install PREFIX="$PREFIX" NSSHARED="$NSSHARED" \
        HOST="$HOST" CC="${CROSS}gcc" AR="${CROSS}ar" COMPONENT_TYPE=lib-static toolchain=gcc \
        "${@:2}" >/dev/null
}

zlib() {
    [ -f "$PREFIX/lib/libz.a" ] && return
    say NSLIB zlib
    local obj=$OUT/zlib
    mkdir -p "$obj" "$PREFIX/include" "$PREFIX/lib/pkgconfig"
    for f in adler32 crc32 deflate infback inffast inflate inftrees trees zutil compress uncompr \
             gzclose gzlib gzread gzwrite; do
        "${CROSS}gcc" $CFLAGS_TARGET -DHAVE_UNISTD_H -c "$SRC/zlib/$f.c" -o "$obj/$f.o"
    done
    "${CROSS}ar" rcs "$PREFIX/lib/libz.a" "$obj"/*.o
    cp "$SRC/zlib/zlib.h" "$SRC/zlib/zconf.h" "$PREFIX/include/"
    cat > "$PREFIX/lib/pkgconfig/zlib.pc" <<EOF
prefix=$PREFIX
Name: zlib
Description: zlib
Version: 1.3.1
Libs: -L\${prefix}/lib -lz
Cflags: -I\${prefix}/include
EOF
}

netsurf() {
    say NETSURF "core and framebuffer frontend"
    local ns=$SRC/netsurf
    cat > "$ns/Makefile.config" <<'EOF'
override NETSURF_USE_CURL := NO
override NETSURF_USE_OPENSSL := NO
override NETSURF_USE_BMP := YES
override NETSURF_USE_GIF := YES
override NETSURF_USE_JPEG := NO
override NETSURF_USE_JPEGXL := NO
override NETSURF_USE_PNG := NO
override NETSURF_USE_WEBP := NO
override NETSURF_USE_DUKTAPE := NO
override NETSURF_USE_NSPSL := YES
override NETSURF_USE_NSLOG := NO
override NETSURF_USE_LIBICONV_PLUG := NO
override NETSURF_USE_UTF8PROC := YES
override NETSURF_USE_NSSVG := NO
override NETSURF_USE_ROSPRITE := NO
override NETSURF_FB_FONTLIB := internal
override NETSURF_HOMEPAGE := "about:welcome"
override NETSURF_FB_RESPATH := /system/netsurf
override NETSURF_FB_FONTPATH := /system/netsurf
override NETSURF_LOG_LEVEL := WARNING
EOF
    cat > "$OUT/objects.mk" <<'EOF'
zuzu-objects: $(OBJECTS) $(MESSAGES)
	@printf '%s\n' $(OBJECTS) > $(ZUZU_OBJLIST)
EOF
    local png_cflags png_ldflags
    png_cflags=$(env -u PKG_CONFIG_PATH -u PKG_CONFIG_LIBDIR pkg-config --cflags libpng 2>/dev/null || echo -I/opt/homebrew/include)
    png_ldflags=$(env -u PKG_CONFIG_PATH -u PKG_CONFIG_LIBDIR pkg-config --libs libpng 2>/dev/null || echo "-L/opt/homebrew/lib -lpng")
    CFLAGS="$CFLAGS_TARGET" "$MAKE" -s -C "$ns" -f Makefile -f "$OUT/objects.mk" zuzu-objects \
        TARGET=framebuffer HOST="$HOST" CC="${CROSS}gcc" AR="${CROSS}ar" BUILD_CC=cc toolchain=gcc \
        NSSHARED="$NSSHARED" PREFIX="$PREFIX" ZUZU_OBJLIST="$OUT/objects.txt" \
        BUILD_LIBPNG_CFLAGS="$png_cflags" BUILD_LIBPNG_LDFLAGS="$png_ldflags" -j8 >/dev/null
    rm -f "$OUT/libnetsurf.a"
    (cd "$ns" && "${CROSS}ar" rcs "$OUT/libnetsurf.a" $(cat "$OUT/objects.txt"))

    local res=$ns/frontends/framebuffer/res
    rm -rf "$OUT/res"
    mkdir -p "$OUT/res"
    for f in adblock.css default.css internal.css quirks.css welcome.html credits.html \
             licence.html; do
        cp -L "$res/$f" "$OUT/res/$f"
    done
    cp -L "$res/en/Messages" "$OUT/res/Messages"
}

fetch
mkdir -p "$OUT"
say NSLIB buildsystem
"$MAKE" -s -C "$SRC/buildsystem" install PREFIX="$PREFIX" >/dev/null
lib libwapcaplet
lib libparserutils
lib libhubbub
lib libdom WITH_EXPAT_BINDING=no WITH_LIBXML_BINDING=no
lib libcss
lib libnsgif
lib libnsbmp
lib libnsutils
lib libnspsl
CFLAGS_TARGET="$CFLAGS_TARGET -Wno-incompatible-pointer-types" lib libutf8proc
lib libnsfb
zlib
netsurf
