#!/usr/bin/env bash
# setup_build_linux.sh OUT: the setup program for Linux as one file that runs on any distribution since 2022 (glibc 2.35): built in an Ubuntu 22.04 container, SDL3, zlib and the C++ library inside.
set -euo pipefail; cd "$(dirname "$0")/.."; OUT=$(realpath -m "${1:?folder}"); mkdir -p "$OUT/portable"; V=3.4.2
podman build -q -t burnout3-rtx-build - > /dev/null <<D
FROM docker.io/library/ubuntu:22.04
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq g++-12 gcc-12 cmake ninja-build pkg-config curl ca-certificates zlib1g-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxfixes-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev libgl-dev libgles-dev libdbus-1-dev libdecor-0-dev > /dev/null
RUN curl -fsSL https://github.com/libsdl-org/SDL/releases/download/release-$V/SDL3-$V.tar.gz | tar xz -C /tmp && CC=gcc-12 cmake -S /tmp/SDL3-$V -B /tmp/b -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_AUDIO=OFF -DSDL_CAMERA=OFF -DCMAKE_INSTALL_PREFIX=/opt/sdl > /dev/null && ninja -C /tmp/b install > /dev/null
D
podman run --rm --network=none --security-opt label=disable -v "$PWD:/src:ro" -v "$OUT/portable:/out" burnout3-rtx-build bash -c '
  export PKG_CONFIG_PATH=$(dirname $(find /opt/sdl -name sdl3.pc)); mkdir /tmp/pc; sed "s/^Libs:.*/& $(pkg-config --static --libs-only-l sdl3 | tr -d "\n")/" $PKG_CONFIG_PATH/sdl3.pc > /tmp/pc/sdl3.pc; export PKG_CONFIG_PATH=/tmp/pc
  CXX="g++-12 -static-libstdc++ -static-libgcc" CC=gcc-12 bash /src/tools/setup_build.sh /out linux'
