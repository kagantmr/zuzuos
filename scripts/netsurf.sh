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
CMAKE=${CMAKE:-cmake}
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
    "libsvgtiny release/0.1.8"
    "nsgenbind release/0.10"
    "netsurf release/3.11"
)
ZLIB_URL=https://github.com/madler/zlib
ZLIB_TAG=v1.3.1
PNG_URL=https://github.com/pnggroup/libpng
PNG_TAG=v1.6.59
JPEG_URL=https://github.com/libjpeg-turbo/libjpeg-turbo
JPEG_TAG=3.2.2
WEBP_URL=https://github.com/webmproject/libwebp
WEBP_TAG=v1.6.0
EXPAT_URL=https://github.com/libexpat/libexpat
EXPAT_TAG=R_2_11_0
FREETYPE_URL=https://github.com/freetype/freetype
FREETYPE_TAG=VER-2-14-3
DEJAVU=dejavu-fonts-ttf-2.37
DEJAVU_URL=https://github.com/dejavu-fonts/dejavu-fonts/releases/download/version_2_37/$DEJAVU.tar.bz2
DEJAVU_SHA=fa9ca4d13871dd122f61258a80d01751d603b4d3ee14095d65453b4e846e17d7

say() { printf '  %-7s %s\n' "$1" "$2"; }

clone() {
    [ -d "$SRC/$1" ] && return
    say FETCH "$1 $2"
    git clone -q -c advice.detachedHead=false --depth 1 -b "$2" "$3" "$SRC/$1"
}

# The fonts come from the release archive: the repository only has their sources.
fonts() {
    [ -d "$SRC/$DEJAVU" ] && return
    say FETCH "$DEJAVU"
    local archive=$SRC/$DEJAVU.tar.bz2
    "$CMAKE" -E rm -f "$archive"
    curl -fsSL -o "$archive" "$DEJAVU_URL"
    "$CMAKE" -E sha256sum "$archive" | grep -q "^$DEJAVU_SHA " || {
        echo "  ERROR   $DEJAVU_URL does not have the expected checksum" >&2
        exit 1
    }
    tar -xjf "$archive" -C "$SRC"
}

fetch() {
    mkdir -p "$SRC"
    for entry in "${REPOS[@]}"; do
        set -- $entry
        clone "$1" "$2" "$GIT_BASE/$1"
    done
    clone zlib "$ZLIB_TAG" "$ZLIB_URL"
    clone libpng "$PNG_TAG" "$PNG_URL"
    clone libjpeg-turbo "$JPEG_TAG" "$JPEG_URL"
    clone libwebp "$WEBP_TAG" "$WEBP_URL"
    clone libexpat "$EXPAT_TAG" "$EXPAT_URL"
    clone freetype "$FREETYPE_TAG" "$FREETYPE_URL"
    fonts
    for p in "$PATCHES"/*.patch; do
        repo=$(basename "$p" .patch)
        if git -C "$SRC/$repo" apply --check "$p" 2>/dev/null; then
            say PATCH "$repo"
            git -C "$SRC/$repo" apply "$p"
        elif ! git -C "$SRC/$repo" apply --reverse --check "$p" 2>/dev/null; then
            # An older version of the patch is applied: start again from the release.
            say PATCH "$repo (updated)"
            git -C "$SRC/$repo" checkout -q -- .
            git -C "$SRC/$repo" apply "$p"
        fi
    done
}

PREFIX=$OUT/prefix
NSSHARED=$PREFIX/share/netsurf-buildsystem
TOOLS=$OUT/tools
export PATH=$TOOLS/bin:$PATH
for dir in /opt/homebrew/opt/bison/bin /usr/local/opt/bison/bin; do
    [ -x "$dir/bison" ] && PATH=$dir:$PATH
done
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

libpng() {
    [ -f "$PREFIX/lib/libpng.a" ] && return
    say NSLIB libpng
    local src=$SRC/libpng obj=$OUT/libpng
    mkdir -p "$obj"
    cp "$src/scripts/pnglibconf.h.prebuilt" "$obj/pnglibconf.h"
    for f in png pngerror pngget pngmem pngpread pngread pngrio pngrtran pngrutil pngset \
             pngtrans pngwio pngwrite pngwtran pngwutil; do
        "${CROSS}gcc" $CFLAGS_TARGET -DPNG_ARM_NEON_OPT=0 -I"$obj" -I"$PREFIX/include" \
            -c "$src/$f.c" -o "$obj/$f.o"
    done
    "${CROSS}ar" rcs "$PREFIX/lib/libpng.a" "$obj"/*.o
    cp "$src/png.h" "$src/pngconf.h" "$obj/pnglibconf.h" "$PREFIX/include/"
    cat > "$PREFIX/lib/pkgconfig/libpng.pc" <<EOF
prefix=$PREFIX
Name: libpng
Description: libpng
Version: ${PNG_TAG#v}
Requires: zlib
Libs: -L\${prefix}/lib -lpng
Cflags: -I\${prefix}/include
EOF
}

# usage: cross_cmake <source-dir> <build-dir> <target> [cmake options]
cross_cmake() {
    "$CMAKE" -S "$1" -B "$2" -G "Unix Makefiles" -DCMAKE_MAKE_PROGRAM="$MAKE" \
        -DCMAKE_SYSTEM_NAME=Generic -DCMAKE_SYSTEM_PROCESSOR="${HOST%%-*}" \
        -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY -DCMAKE_C_COMPILER="${CROSS}gcc" \
        -DCMAKE_C_FLAGS="$CFLAGS_TARGET" -DCMAKE_BUILD_TYPE=None "${@:4}" >/dev/null
    "$CMAKE" --build "$2" --target "$3" -j8 >/dev/null
}

# usage: pc <name> <version> <library> [include-subdir]
pc() {
    cat > "$PREFIX/lib/pkgconfig/$1.pc" <<EOF
prefix=$PREFIX
Name: $1
Description: $1
Version: $2
Libs: -L\${prefix}/lib -l$3
Cflags: -I\${prefix}/include${4:+/$4}
EOF
}

libjpeg() {
    [ -f "$PREFIX/lib/libjpeg.a" ] && return
    say NSLIB libjpeg-turbo
    local obj=$OUT/libjpeg
    cross_cmake "$SRC/libjpeg-turbo" "$obj" jpeg-static \
        -DENABLE_SHARED=0 -DWITH_SIMD=0 -DWITH_TURBOJPEG=0
    cp "$obj/libjpeg.a" "$PREFIX/lib/"
    cp "$obj/jconfig.h" "$SRC"/libjpeg-turbo/src/{jpeglib,jmorecfg,jerror}.h "$PREFIX/include/"
}

# Only the decoder.
libwebp() {
    [ -f "$PREFIX/lib/libwebpdecoder.a" ] && return
    say NSLIB libwebp
    local obj=$OUT/libwebp
    cross_cmake "$SRC/libwebp" "$obj" webpdecoder -DWEBP_ENABLE_SIMD=0 -DWEBP_USE_THREAD=0 \
        -DWEBP_BUILD_{ANIM_UTILS,CWEBP,DWEBP,GIF2WEBP,IMG2WEBP,VWEBP,WEBPINFO,LIBWEBPMUX,WEBPMUX,EXTRAS}=0
    mkdir -p "$PREFIX/include/webp"
    cp "$SRC"/libwebp/src/webp/{decode,types}.h "$PREFIX/include/webp/"
    pc libwebp "${WEBP_TAG#v}" webpdecoder
    cp "$obj/libwebpdecoder.a" "$PREFIX/lib/"
}

# getentropy() is in gui/netsurf/entropy.c.
expat() {
    [ -f "$PREFIX/lib/libexpat.a" ] && return
    say NSLIB expat
    local src=$SRC/libexpat/expat/lib obj=$OUT/expat
    mkdir -p "$obj"
    : > "$obj/expat_config.h"
    for f in xmlparse xmlrole xmltok xcs random_getentropy; do
        "${CROSS}gcc" $CFLAGS_TARGET -I"$obj" -DHAVE_GETENTROPY -DBYTEORDER=1234 -DXML_STATIC -DXML_NS \
            -DXML_DTD -DXML_GE=1 -DXML_CONTEXT_BYTES=1024 -c "$src/$f.c" -o "$obj/$f.o"
    done
    cp "$src/expat.h" "$src/expat_external.h" "$PREFIX/include/"
    pc expat "$(echo "${EXPAT_TAG#R_}" | tr _ .)" expat
    "${CROSS}ar" rcs "$PREFIX/lib/libexpat.a" "$obj"/*.o
}

freetype() {
    [ -f "$PREFIX/lib/libfreetype.a" ] && return
    say NSLIB freetype
    local obj=$OUT/freetype
    cross_cmake "$SRC/freetype" "$obj" freetype \
        -DFT_DISABLE_{ZLIB,BZIP2,PNG,HARFBUZZ,BROTLI}=TRUE
    "$CMAKE" -E copy_directory "$SRC/freetype/include" "$PREFIX/include/freetype2"
    "$CMAKE" -E copy_directory "$obj/include" "$PREFIX/include/freetype2"
    pc freetype2 "$(echo "${FREETYPE_TAG#VER-}" | tr - .)" freetype freetype2
    cp "$obj/libfreetype.a" "$PREFIX/lib/"
}

# Runs on the build machine: makes the JavaScript bindings from their WebIDL. Needs flex and
# bison 3 (macOS ships 2.3; Homebrew's is used if it is installed).
nsgenbind() {
    [ -x "$TOOLS/bin/nsgenbind" ] && return
    say NSTOOL nsgenbind
    "$MAKE" -s -C "$SRC/buildsystem" install PREFIX="$TOOLS" >/dev/null
    "$MAKE" -s -C "$SRC/nsgenbind" install PREFIX="$TOOLS" \
        NSSHARED="$TOOLS/share/netsurf-buildsystem" CC=cc BUILD_CC=cc >/dev/null
}

netsurf() {
    say NETSURF "core and framebuffer frontend"
    local ns=$SRC/netsurf
    cat > "$ns/Makefile.config" <<'EOF'
override NETSURF_USE_CURL := NO
override NETSURF_USE_OPENSSL := NO
override NETSURF_USE_BMP := YES
override NETSURF_USE_GIF := YES
override NETSURF_USE_JPEG := YES
override NETSURF_USE_JPEGXL := NO
override NETSURF_USE_PNG := YES
override NETSURF_USE_WEBP := YES
override NETSURF_USE_DUKTAPE := YES
override NETSURF_USE_NSPSL := YES
override NETSURF_USE_NSLOG := NO
override NETSURF_USE_LIBICONV_PLUG := NO
override NETSURF_USE_UTF8PROC := YES
override NETSURF_USE_NSSVG := YES
override NETSURF_USE_ROSPRITE := NO
override NETSURF_FB_FONTLIB := freetype
override NETSURF_FB_FONT_SANS_SERIF := DejaVuSansCondensed.ttf
override NETSURF_FB_FONT_SANS_SERIF_BOLD := DejaVuSansCondensed-Bold.ttf
override NETSURF_FB_FONT_SANS_SERIF_ITALIC := DejaVuSansCondensed-Oblique.ttf
override NETSURF_FB_FONT_SANS_SERIF_ITALIC_BOLD := DejaVuSansCondensed-BoldOblique.ttf
override NETSURF_FB_FONT_SERIF := DejaVuSerifCondensed.ttf
override NETSURF_FB_FONT_SERIF_BOLD := DejaVuSerifCondensed-Bold.ttf
override NETSURF_FB_FONT_MONOSPACE := DejaVuSansMono.ttf
override NETSURF_FB_FONT_MONOSPACE_BOLD := DejaVuSansMono-Bold.ttf
override NETSURF_HOMEPAGE := "about:welcome"
override NETSURF_FB_RESPATH := /system/netsurf
override NETSURF_FB_FONTPATH := /system/netsurf/fonts
override NETSURF_LOG_LEVEL := WARNING
EOF
    # Its objects sit in the source tree, shared by every preset, and do not depend on the options.
    local stamp=$ns/build/zuzu-stamp want
    want=$(cat "$ns/Makefile.config"; echo "$CROSS $CFLAGS_TARGET $PREFIX")
    if [ "$(cat "$stamp" 2>/dev/null)" != "$want" ]; then
        rm -rf "$ns/build"
        mkdir -p "$ns/build"
        printf '%s\n' "$want" > "$stamp"
    fi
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
    mkdir -p "$OUT/res/fonts"
    cp "$SRC/$DEJAVU/LICENSE" "$OUT/res/fonts/"
    for f in $(sed -n 's/^override NETSURF_FB_FONT_.* := //p' "$ns/Makefile.config"); do
        cp "$SRC/$DEJAVU/ttf/$f" "$OUT/res/fonts/"
    done
}

fetch
mkdir -p "$OUT"
say NSLIB buildsystem
"$MAKE" -s -C "$SRC/buildsystem" install PREFIX="$PREFIX" >/dev/null
lib libwapcaplet
lib libparserutils
lib libhubbub
expat
lib libdom WITH_EXPAT_BINDING=yes WITH_LIBXML_BINDING=no
lib libcss
lib libnsgif
lib libnsbmp
lib libnsutils
lib libnspsl
CFLAGS_TARGET="$CFLAGS_TARGET -Wno-incompatible-pointer-types" lib libutf8proc
lib libnsfb
CFLAGS_TARGET="$CFLAGS_TARGET -Wno-error" lib libsvgtiny
zlib
libpng
libjpeg
libwebp
freetype
nsgenbind
netsurf
