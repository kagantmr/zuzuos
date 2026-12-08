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

CMake 3.31+, Ninja, Python 3, QEMU, and an Arm GNU Toolchain that bundles newlib
(`arm-none-eabi` and `aarch64-none-elf`); the kernel builds with its own default
toolchain.

```bash
git submodule update --init
```

```bash
cmake --preset arm-vexpress-a15
```

```bash
cmake --build --preset arm-vexpress-a15
```

```bash
cmake --build --preset arm-vexpress-a15 --target smoke
```

`cmake --list-presets` lists the boards. The build directory is `build/<preset>/`:
the kernel build in `kernel/`, its SDK in `sdk/`, and the userland in `os/`
(`initrd.cpio`, `sd.img`, `bin/*.elf`).

| Target              | What it does                                                    |
| ------------------- | --------------------------------------------------------------- |
| `run` / `debug`     | boot under QEMU (`NET=bridged\|pcap`, `GRAPHIC=1` from the env) |
| `smoke`             | boot headless and check it came up                              |
| `smoke-all`         | configure, build and smoke every preset                         |
| `sdimg`             | the SD card image                                               |
| `bootfs`/`bootimg`  | the Pi 4 boot partition; `rpi4-firmware` fetches the firmware   |
| `menuconfig`        | the zuzuOS config (`LOG_LEVEL`, optimization, debug)            |
| `kernel-menuconfig` | the kernel config                                               |
| `sysroot`           | install the sysroot in `build/<preset>/os/sysroot/`             |
| `sep-check`         | fail if userland includes kernel headers                        |
| `doc-check`         | strict docs over `docs/doc-scope`; `doc-report` with `DIR=`     |

To build against a kernel checkout next to this one instead of the submodule, put
a preset in `CMakeUserPresets.json` (untracked) that inherits one of ours and sets
`ZUZU_SOURCE_DIR`, with its own `binaryDir`:

```json
{
  "version": 9,
  "configurePresets": [
    {
      "name": "dev-vexpress-a15",
      "inherits": "arm-vexpress-a15",
      "binaryDir": "${sourceDir}/build/${presetName}",
      "cacheVariables": { "ZUZU_SOURCE_DIR": "${sourceDir}/../zuzu" }
    }
  ],
  "buildPresets": [{ "name": "dev-vexpress-a15", "configurePreset": "dev-vexpress-a15" }]
}
```

### Programs

A program is a directory under `drivers/`, `services/`, `shell/`, `utils/`, `apps/`
or `tests/` with a `CMakeLists.txt`:

```cmake
zuzu_add_program(ifconfig LIBS zuzu::net SOURCES main.c)
```

`LIBC newlib` builds it against newlib and libposix instead of zlibc. A program
sees the headers of the libraries in `LIBS` and their dependencies only. It is
built when a board's manifest in `boards/<arch>/<board>/` lists it.

### Out of tree

The sysroot carries the headers, libraries, `crt0.o`, `user.ld`, a toolchain file
and `ZuzuOSConfig.cmake`. `examples/hello/` builds against it:

```bash
cmake --build --preset arm-vexpress-a15 --target sysroot
```

```bash
cmake -S examples/hello -B build/hello -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/build/arm-vexpress-a15/os/sysroot/share/cmake/zuzu.cmake
```

```bash
cmake --build build/hello
```

## Third-party components

| Component   | Location                   | License       | Upstream                                           |
| ----------- | -------------------------- | ------------- | -------------------------------------------------- |
| LVGL        | `vendor/lvgl/` (submodule) | MIT           | [lvgl/lvgl](https://github.com/lvgl/lvgl)          |
| FatFs R0.16 | `services/fsd/fatfs/`      | FatFs license | [elm-chan.org/fsw/ff](http://elm-chan.org/fsw/ff/) |
