#!/bin/sh
# Usage: scripts/qemu.sh run|debug|smoke <vars-file>
# Boots zuzuOS under QEMU with the build's settings from <vars-file> (written by
# cmake/run.cmake). run honours NET, GRAPHIC, GFX_BACKEND and PCAP_FILE from the
# environment; QEMU_SD_DRIVE in the environment replaces the board's SD drive.
set -eu
mode=$1
env_drive=${QEMU_SD_DRIVE-__unset__}
. "$2"
[ "$env_drive" = __unset__ ] || QEMU_SD_DRIVE=$env_drive

NET=${NET:-}
GRAPHIC=${GRAPHIC:-}
PCAP_FILE=${PCAP_FILE:-/tmp/zuzu.pcap}
if [ "$(uname -s)" = Darwin ]; then GFX_BACKEND=${GFX_BACKEND:-cocoa}; else GFX_BACKEND=${GFX_BACKEND:-gtk}; fi

case "$GRAPHIC" in
1|y|yes) display="-display $GFX_BACKEND,zoom-to-fit=on -serial mon:stdio" ;;
*) display=-nographic ;;
esac

# shellcheck disable=SC2086
set -- $QEMU_MACHINE_ARGS -dtb "$QEMU_DTB" -initrd "$QEMU_INITRD" $QEMU_SD_DRIVE -kernel "$QEMU_KERNEL"

case "$mode" in
run)
    case "$NET" in
    ""|user) net=$QEMU_BOARD_NET; sudo= ;;
    bridged|pcap)
        if [ -z "$QEMU_NIC_MODEL" ]; then
            echo "run: this board has no QEMU NIC model with a zuzuOS driver; NET=$NET needs one" >&2
            exit 1
        fi
        if [ "$NET" = bridged ]; then
            net="-nic vmnet-bridged,model=$QEMU_NIC_MODEL,ifname=en0,mac=52:54:00:ab:cd:ef"; sudo=sudo
        else
            net="-net nic,model=$QEMU_NIC_MODEL -net user,id=n0 -object filter-dump,id=f0,netdev=n0,file=$PCAP_FILE"; sudo=
        fi ;;
    *) echo "run: NET='$NET': want user, bridged or pcap" >&2; exit 1 ;;
    esac
    echo "QEMU $QEMU_KERNEL${NET:+ [$NET]}${GRAPHIC:+ [graphic]} (Ctrl-A X quits)"
    # shellcheck disable=SC2086
    $sudo "$QEMU_BIN" "$@" $display $net
    if [ "$NET" = pcap ]; then echo "PCAP wrote $PCAP_FILE (read with: tcpdump -nr $PCAP_FILE)"; fi
    ;;
debug)
    # shellcheck disable=SC2086
    exec "$QEMU_BIN" "$@" -nographic $QEMU_BOARD_NET -S -gdb tcp::1234
    ;;
smoke)
    if [ -n "$SMOKE_FULL" ]; then smoke_mode=; echo "SMOKE zztest"; else smoke_mode=--prompt-only; echo "SMOKE prompt only"; fi
    # shellcheck disable=SC2086
    exec "$PYTHON" "$SMOKE_PY" $smoke_mode --timeout "$SMOKE_TIMEOUT" -- \
        "$QEMU_BIN" "$@" -nographic -no-reboot $QEMU_BOARD_NET
    ;;
*) echo "usage: $0 run|debug|smoke <vars-file>" >&2; exit 2 ;;
esac
