#!/usr/bin/env bash
# Usage: tests/run_qemu.sh <board> <boot-manifest> [timeout-seconds] [log-file]
#   PRESET=<name>       CMake preset whose kernel to boot (default: arm-<board>)
#   VERDICT=<name>      test whose "<name>: PASSED|FAILED" line ends the run
#                       (default: schedtest)
#   ALLOW_USER_FAULTS=1 tolerate "Oops! Segmentation fault" and "Oops! '...' killed:" lines,
#                       for tests that fault clients on purpose
#   SD_MANIFEST=<file>  build a fresh SD image from this manifest and boot with it
#   SVC_MANIFEST=<file> with SD_MANIFEST: also stage these SD services (default: none)
#
# Builds the preset's kernel, then a throwaway userland with the given boot
# manifest against its SDK, boots it under QEMU and waits for a
# "<VERDICT>: PASSED|FAILED" line. Exit status:
#   0  PASSED and no kernel fault in the log
#   1  FAILED, or "Oops!" / "Kernel fault" / "panic" in the log
#   2  timeout, bad arguments, or the build/boot did not start
set -u

if [ $# -lt 2 ]; then
    echo "usage: $0 <board> <boot-manifest> [timeout-seconds] [log-file]" >&2
    exit 2
fi

BOARD=$1
MANIFEST=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
TIMEOUT=${3:-120}
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/zuzu-run.XXXXXX")
LOG=${4:-$OUT/qemu.log}
VERDICT=${VERDICT:-schedtest}
PRESET=${PRESET:-arm-$BOARD}
SB=$ROOT/build/$PRESET

cd "$ROOT" || exit 2

if ! { cmake --preset "$PRESET" && cmake --build --preset "$PRESET" --target kernel; } \
        >"$OUT/kernel.log" 2>&1; then
    echo "kernel build failed; see $OUT/kernel.log" >&2
    exit 2
fi
cache() { sed -n "s/^$1:[A-Z]*=//p" "$SB/CMakeCache.txt"; }
ARCH=$(cache ZUZU_ARCH)
SDK=$SB/sdk/lib/cmake/ZuzuKernel

SD_ARGS=
SD_IMG=$SB/os/sd.img
if [ -n "${SD_MANIFEST:-}" ]; then
    SD_MANIFEST=$(cd "$(dirname "$SD_MANIFEST")" && pwd)/$(basename "$SD_MANIFEST")
    SVC=NONE
    if [ -n "${SVC_MANIFEST:-}" ]; then
        SVC=$(cd "$(dirname "$SVC_MANIFEST")" && pwd)/$(basename "$SVC_MANIFEST")
    fi
    SD_ARGS="-DZUZUOS_SD_MANIFEST=$SD_MANIFEST -DZUZUOS_SVC_MANIFEST=$SVC"
    SD_IMG=$OUT/build/sd.img
fi

# shellcheck disable=SC2086
if ! { cmake -S "$ROOT" -B "$OUT/build" -G Ninja -DZUZUOS_USERLAND=ON \
            -DCMAKE_TOOLCHAIN_FILE="$SDK/toolchain-$ARCH.cmake" -DZuzuKernel_DIR="$SDK" \
            -DZUZU_CROSS="$(cache ZUZUOS_CROSS)" -DZUZU_SOURCE_DIR="$(cache ZUZU_SOURCE_DIR)" \
            -DZUZUOS_BOOT_MANIFEST="$MANIFEST" $SD_ARGS &&
        cmake --build "$OUT/build" --target initrd $([ -n "$SD_ARGS" ] && echo sdimg); } \
        >"$OUT/build.log" 2>&1; then
    echo "build failed; see $OUT/build.log" >&2
    exit 2
fi
DRIVE=
[ -f "$SD_IMG" ] && DRIVE="-snapshot -drive file=$SD_IMG,if=sd,format=raw"

: >"$LOG"
QEMU_SD_DRIVE="$DRIVE" sh "$ROOT/scripts/qemu.sh" run "$OUT/build/qemu.vars" \
    >"$LOG" 2>&1 </dev/null &
QEMU_PID=$!

FaultLines()
{
    local lines
    lines=$(grep -a -E 'Oops!|Kernel fault|panic' "$LOG")
    if [ -n "${ALLOW_USER_FAULTS:-}" ]; then
        lines=$(printf '%s\n' "$lines" | grep -a -v -E "Oops! Segmentation fault|Oops! '[^']*' \(S?PID [0-9]+, TID [0-9]+\) killed:")
    fi
    printf '%s' "$lines" | grep -a -v '^$'
}

stop_qemu()
{
    pkill -f "$(basename "$OUT")/build/initrd.cpio" 2>/dev/null
    kill "$QEMU_PID" 2>/dev/null
    wait "$QEMU_PID" 2>/dev/null
}
trap stop_qemu EXIT

verdict=
deadline=$((SECONDS + TIMEOUT))
while [ $SECONDS -lt $deadline ]; do
    if grep -a -q -E "$VERDICT: (PASSED|FAILED)" "$LOG"; then
        verdict=$(grep -a -o -E "$VERDICT: (PASSED|FAILED)" "$LOG" | tail -1)
        break
    fi
    if [ -n "$(FaultLines)" ]; then
        break
    fi
    kill -0 "$QEMU_PID" 2>/dev/null || break
    sleep 1
done

status=0
if [ -n "$(FaultLines)" ]; then
    echo "FAIL: kernel fault in log ($LOG)" >&2
    FaultLines | head -3 >&2
    status=1
fi
case "$verdict" in
*PASSED) ;;
*FAILED) echo "FAIL: $verdict ($LOG)" >&2; status=1 ;;
*)
    if [ $status -eq 0 ]; then
        echo "FAIL: timed out after ${TIMEOUT}s with no verdict ($LOG)" >&2
        status=2
    fi
    ;;
esac
[ $status -eq 0 ] && echo "PASS: $verdict ($LOG)"
exit $status
