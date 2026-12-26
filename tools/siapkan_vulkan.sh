#!/usr/bin/env bash
# MesaBO2-Switch (NVK statis), glslang dan header Vulkan, semuanya dipin: tools/siapkan_vulkan.sh <nx>
# Jalurnya ditulis ke <nx>/vulkan.env (dibaca tools/build.sh dan tools/uji_render.sh).
set -euo pipefail
NX=$1; V=$NX/vulkan; : "${DEVKITPRO:=/opt/devkitpro}"; export DEVKITPRO
rm -rf "$V"; mkdir -p "$V"
ambil() {
    git init -q "$V/$1"
    for i in 1 2 3 4 5; do git -C "$V/$1" fetch -q --depth 1 "https://github.com/$2.git" "$3" && break; sleep 10; done
    git -C "$V/$1" checkout -q "$3"; echo "$1 $3"
}
ambil mesabo2 ifrittrifi/MesaBO2-Switch ec3db004e54066cacac044e3f051ec8e1e208472
ambil glslang KhronosGroup/glslang 8a85691a0740d390761a1008b4696f57facd02c4
SDK=$(sh "$V/mesabo2/tools/fetch-sdk.sh" "$V/sdk" | tail -n1); SDK=${SDK#MESA_SDK=}
rm -f "$V/sdk/kit.zip"
mkdir -p "$V/include"; cp -r "$SDK/include/vulkan" "$SDK/include/vk_video" "$V/include/"   # tanpa header EGL/GL
L=${WIINX_LAUNCHER:-}
cmake -S "$V/glslang" -B "$V/glslang-build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$V/glslang-switch" -DCMAKE_INSTALL_LIBDIR=lib \
    -DGLSLANG_ENABLE_INSTALL=ON -DENABLE_OPT=OFF -DENABLE_HLSL=OFF -DENABLE_GLSLANG_BINARIES=OFF -DENABLE_SPVREMAPPER=OFF \
    -DGLSLANG_TESTS=OFF -DBUILD_SHARED_LIBS=OFF -DENABLE_RTTI=ON -DENABLE_EXCEPTIONS=ON \
    -DCMAKE_C_COMPILER_LAUNCHER="$L" -DCMAKE_CXX_COMPILER_LAUNCHER="$L" > "$V/glslang.log" || { cat "$V/glslang.log"; exit 1; }
cmake --build "$V/glslang-build" >> "$V/glslang.log" || { tail -40 "$V/glslang.log"; exit 1; }
cmake --install "$V/glslang-build" >> "$V/glslang.log"
printf 'export MESA_SDK=%q MESABO2_DIR=%q GLSLANG_DIR=%q VULKAN_HEADERS=%q\n' "$SDK" "$V/mesabo2" "$V/glslang-switch" "$V/include" > "$NX/vulkan.env"
cat "$NX/vulkan.env"
ls "$V/glslang-switch/lib" "$V/glslang-switch/include/glslang"
