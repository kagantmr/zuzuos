# boards/arm/vexpress-a15/board.cmake - zuzuOS settings for this board, read after
# the kernel SDK. A board may set:
#   ZUZUOS_SMOKE_FULL   smoke runs zztest off the SD card, not just the shell prompt
#   ZUZU_QEMU_MEM       guest RAM for run, debug and smoke, over the kernel's default

set(ZUZUOS_SMOKE_FULL ON)
set(ZUZU_QEMU_MEM 512M)
