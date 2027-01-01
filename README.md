# zuzuOS

![zuzuOS: the terminal in the night theme, the web browser and theme picker in win98, the file manager in classic, and the full-screen console](docs/img/screenshots.png)

zuzuOS is the userspace that runs on top of the [zuzu microkernel](https://github.com/kagantmr/zuzu). with userspace drivers, services for protocol stacks, shell and other applications. 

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

The toolchain requires CMake 3.31+, Ninja, Python 3, QEMU, and an Arm GNU Toolchain that bundles newlib
(`arm-none-eabi` or `aarch64-none-elf` will work):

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

To build against a kernel checkout next to this one instead of the submodule, put
a preset in `CMakeUserPresets.json` that inherits one of the repository and sets
`ZUZU_SOURCE_DIR` with its own `binaryDir`:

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

`LIBC newlib` will build it against newlib and libposix instead of zlibc. A program
can only see the headers of the libraries in `LIBS` and their dependencies. It is
built when a board's manifest in `boards/<arch>/<board>/` lists it.

### Out of tree

The sysroot carries the headers, libraries, `crt0.o`, `user.ld`, a toolchain file
and `ZuzuOSConfig.cmake`.

```bash
cmake --build --preset arm-vexpress-a15 --target sysroot
```

```bash
cmake -S examples/hello -B build/hello -G Ninja -DCMAKE_TOOLCHAIN_FILE=$PWD/build/arm-vexpress-a15/os/sysroot/share/cmake/zuzu.cmake
```

```bash
cmake --build build/hello
```

## Status

| Feature                             | Status  | Version (planned or complete) |
| ----------------------------------- | ------- | ----------------------------- |
| User: Booting into a shell          | done    | zuzuOS v0.5                   | 
| BSP: UART & SD card drivers         | done    | zuzuOS v0.5                   |
| Network stack: link layer, IP       | done    | zuzuOS v0.7                   |
| Network stack: UDP & TCP            | done    | zuzuOS v0.8                   |
| BSP: Graphics stack & KMI drivers   | done    | zuzuOS v0.8                   |
| Raspberry Pi 4: Ethernet (GENET)    | done    | zuzuOS v0.8                   |
| Network stack: multiple devices     | done    | zuzuOS v0.8                   |
| Resurrection: Driver crash recovery | done    | zuzuOS v0.8                   |
| Resurrection: Full crash recovery   | pending | zuzuOS v0.9                   | 
| User: full user acct support        | pending | zuzuOS v1.0 Sherbet           |  


## Third-party components

| Component   | Location                   | License       | Upstream                                           |
| ----------- | -------------------------- | ------------- | -------------------------------------------------- |
| LVGL        | `vendor/lvgl/` (submodule) | MIT           | [lvgl/lvgl](https://github.com/lvgl/lvgl)          |
| Monocypher  | `vendor/monocypher/`       | CC0 / BSD-2   | [LoupVaillant/Monocypher](https://github.com/LoupVaillant/Monocypher) (4.0.2) |
| Mbed TLS    | fetched by `cmake/mbedtls.cmake` | Apache-2.0 / GPL-2.0+ | [Mbed-TLS/mbedtls](https://github.com/Mbed-TLS/mbedtls) (4.1.2 LTS) |
| Root certificates | `sdroot/system/tls/` | MPL 2.0       | Mozilla, from [certifi](https://github.com/certifi/python-certifi) |
| libpng, libjpeg-turbo | fetched by `scripts/netsurf.sh`, for NetSurf | libpng-2.0; IJG, BSD-3 | [pnggroup/libpng](https://github.com/pnggroup/libpng), [libjpeg-turbo](https://github.com/libjpeg-turbo/libjpeg-turbo) |
| FreeType, libwebp, expat | fetched by `scripts/netsurf.sh`, for NetSurf | FTL, BSD-3, MIT | [freetype](https://github.com/freetype/freetype), [libwebp](https://github.com/webmproject/libwebp), [libexpat](https://github.com/libexpat/libexpat) |
| DejaVu fonts | fetched by `scripts/netsurf.sh`, for NetSurf | Bitstream Vera, public domain | [dejavu-fonts](https://github.com/dejavu-fonts/dejavu-fonts) |
| FatFs R0.16 | `services/fsd/fatfs/`      | FatFs license | [elm-chan.org/fsw/ff](http://elm-chan.org/fsw/ff/) |

## Credits

- zuzuFONT designed by Esther
- zuzu logo designed by Zoz
