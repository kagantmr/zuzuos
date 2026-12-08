#!/bin/sh
# Usage: scripts/mkfatimg.sh <image> <dir> <size-MiB> <label>
# FAT32 image of <dir>. macOS uses hdiutil, which writes a partitioned (MBR) image;
# elsewhere mkfs.fat + mtools write a bare filesystem.
set -eu
img=$1 dir=$2 size=$3 label=$4

mkdir -p "$(dirname "$img")"
rm -f "$img" "$img.dmg"
if [ "$(uname -s)" = Darwin ]; then
    COPYFILE_DISABLE=1 hdiutil create -srcfolder "$dir" -fs "MS-DOS FAT32" \
        -volname "$label" -size "${size}m" -format UDIF "$img" >/dev/null
    mv "$img.dmg" "$img"
    mnt=$(mktemp -d)
    hdiutil attach "$img" -mountpoint "$mnt" -nobrowse >/dev/null
    dot_clean -m "$mnt"
    hdiutil detach "$mnt" >/dev/null
    rmdir "$mnt"
else
    command -v mkfs.fat >/dev/null || { echo "mkfatimg: install dosfstools" >&2; exit 1; }
    command -v mcopy >/dev/null || { echo "mkfatimg: install mtools" >&2; exit 1; }
    dd if=/dev/zero of="$img" bs=1M count="$size" status=none
    mkfs.fat -F 32 -n "$label" "$img" >/dev/null
    mcopy -i "$img" -s "$dir"/* ::
fi
