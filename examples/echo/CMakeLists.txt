# A libmsg service and its client, built like examples/hello:
#
#   cmake --build --preset arm-vexpress-a15 --target sysroot
#   cmake -S examples/echo -B /tmp/echo -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=$PWD/build/arm-vexpress-a15/os/sysroot/share/cmake/zuzu.cmake
#   cmake --build /tmp/echo

cmake_minimum_required(VERSION 3.31)
project(echo C ASM)

find_package(ZuzuOS REQUIRED)

zuzu_add_program(echosvc SOURCES echosvc.c LIBS zuzu::msg zuzu::util)
zuzu_add_program(echocli SOURCES echocli.c LIBS zuzu::msg)
