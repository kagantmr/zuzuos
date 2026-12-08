# zuzuOS

Userland and system images for the [zuzu](https://github.com/kagantmr/zuzu) microkernel.
The kernel is the `zuzu/` submodule, pinned to a known-good commit.

```
programs     drivers/ services/ shell/ utils/ apps/ tests/
zuzu libs    lib/libztask lib/libnet lib/libfs lib/libdev lib/libutil
libc         lib/libc (zlibc), or newlib with lib/libposix
libzuzu      lib/libzuzu: syscalls, IPC, console plumbing, crt0
--------     zuzu/abi, zuzu/common
kernel       zuzu/
```

Each board's packing lists are under `boards/<arch>/<board>/`.

## Build

```bash
git submodule update --init
```

```bash
gmake BOARD=vexpress-a15
```

```bash
gmake BOARD=vexpress-a15 smoke
```

To build against a kernel checkout next to this one instead of the submodule:

```bash
echo 'ZUZU := ../zuzu' > local.mk
```

`gmake help` lists the targets. Kernel configuration lives in the kernel build:
`gmake BOARD=<board> menuconfig`.

The GNU Make build is temporary; a CMake superbuild will replace it.

## Third-party components

| Component   | Location                   | License       | Upstream                                           |
| ----------- | -------------------------- | ------------- | -------------------------------------------------- |
| LVGL        | `vendor/lvgl/` (submodule) | MIT           | [lvgl/lvgl](https://github.com/lvgl/lvgl)          |
| FatFs R0.16 | `services/fsd/fatfs/`      | FatFs license | [elm-chan.org/fsw/ff](http://elm-chan.org/fsw/ff/) |
