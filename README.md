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

`gmake help` lists the targets. Kernel configuration lives in the kernel build:
`gmake BOARD=<board> menuconfig`.

The GNU Make build is temporary; a CMake superbuild will replace it.
