#!/usr/bin/env bash
# Install the Linux build toolchain on Ubuntu 24.04 and its derivatives (Linux Mint 22): clang 20, lld, Ninja, the
# libraries tools/build_game.py links, the .NET 10 SDK with NativeAOT for tools/build_xlate.py, and, built from their
# upstream release tags into /usr/local, the versions the Windows toolchain pins (installer/toolchain.lock) where the
# distribution's are older or missing: SDL3, the Vulkan headers and the Vulkan Memory Allocator header.
#
#     bash tools/setup_linux.sh
#
# Runs apt and the installs into /usr/local through sudo. Sources are kept in ~/.cache/pluckomp-deps.
# PLUCKOMP_SKIP_DOTNET=1 leaves the .NET SDK out (the release workflow takes it from actions/setup-dotnet); playing
# through the Linux launcher, which ships the translator prebuilt, does not need it either.
set -euo pipefail

SDL_TAG=release-3.4.20
VK_HEADERS_TAG=v1.4.363
VMA_TAG=v3.5.0
LLVM=20
SRC="${XDG_CACHE_HOME:-$HOME/.cache}/pluckomp-deps"

echo "== apt packages"
sudo apt-get update
sudo apt-get install -y \
    clang-$LLVM lld-$LLVM ninja-build cmake pkg-config git python3-venv \
    libvulkan-dev vulkan-tools vulkan-validationlayers glslc spirv-tools \
    libvpx-dev libopus-dev zlib1g-dev \
    $([ "${PLUCKOMP_SKIP_DOTNET:-}" = 1 ] || echo dotnet-sdk-10.0 dotnet-sdk-aot-10.0) \
    libasound2-dev libpulse-dev libpipewire-0.3-dev \
    libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev \
    libxkbcommon-dev libwayland-dev wayland-protocols libdecor-0-dev libegl1-mesa-dev libgles2-mesa-dev \
    libdrm-dev libgbm-dev libdbus-1-dev libibus-1.0-dev libudev-dev libusb-1.0-0-dev

# build_game.py and NativeAOT call plain clang / clang++; point them at clang 20 without touching the distribution's
# alternatives.
echo "== clang $LLVM as clang"
for t in clang clang++ ld.lld lld llvm-ar; do
    sudo ln -sf /usr/lib/llvm-$LLVM/bin/$t /usr/local/bin/$t
done

fetch() {   # fetch <url> <tag> <dir>
    if [ -d "$SRC/$3/.git" ]; then
        git -C "$SRC/$3" fetch --depth 1 origin tag "$2"
        git -C "$SRC/$3" checkout -q "$2"
    else
        git clone --depth 1 --branch "$2" "$1" "$SRC/$3"
    fi
}
mkdir -p "$SRC"

echo "== Vulkan headers $VK_HEADERS_TAG"
fetch https://github.com/KhronosGroup/Vulkan-Headers.git $VK_HEADERS_TAG Vulkan-Headers
cmake -S "$SRC/Vulkan-Headers" -B "$SRC/Vulkan-Headers/build" -G Ninja -DCMAKE_INSTALL_PREFIX=/usr/local
sudo cmake --install "$SRC/Vulkan-Headers/build"

echo "== Vulkan Memory Allocator $VMA_TAG"
fetch https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git $VMA_TAG VulkanMemoryAllocator
sudo install -Dm644 "$SRC/VulkanMemoryAllocator/include/vk_mem_alloc.h" /usr/local/include/vk_mem_alloc.h

echo "== SDL3 $SDL_TAG"
fetch https://github.com/libsdl-org/SDL.git $SDL_TAG SDL
cmake -S "$SRC/SDL" -B "$SRC/SDL/build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr/local \
    -DCMAKE_C_COMPILER=clang -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_STATIC=OFF
cmake --build "$SRC/SDL/build"
sudo cmake --install "$SRC/SDL/build"
sudo ldconfig

echo "== done"
for t in clang ninja glslc spirv-val dotnet; do printf '%-10s %s\n' "$t" "$(command -v $t || echo MISSING)"; done
pkg-config --modversion sdl3 vulkan vpx opus zlib
