# An out-of-tree zuzuOS program, built against an installed sysroot:
#
#   cmake --build --preset arm-vexpress-a15 --target sysroot
#   cmake -S examples/hello -B /tmp/hello -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=$PWD/build/arm-vexpress-a15/os/sysroot/share/cmake/zuzu.cmake
#   cmake --build /tmp/hello

cmake_minimum_required(VERSION 3.31)
project(hello C ASM)

find_package(ZuzuOS REQUIRED)

zuzu_add_program(hello SOURCES hello.c LIBS zuzu::util)
zuzu_add_program(hello-newlib LIBC newlib SOURCES hello.c LIBS zuzu::util)
