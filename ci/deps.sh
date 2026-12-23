#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Install the packages one CI role needs inside a Debian container (debian:trixie or debian:forky).
#   ci/deps.sh <role>...
# Roles: format, build, llvm, mingw64, mingw32, linux, android, release.
# The workflow first installs ca-certificates, curl, git and unzip, which the checkout and the downloads need.
# The container runs as root, so no sudo is used. LLVM comes from the apt.llvm.org Debian archive.
set -euo pipefail

LLVM_VERSION=23
ANDROID_HOME=${ANDROID_HOME:-/opt/android-sdk}
ANDROID_TOOLS_ZIP=commandlinetools-linux-11076708_latest.zip
ANDROID_NDK=29.0.14206865
ANDROID_PLATFORM=android-35
ANDROID_BUILD_TOOLS=35.0.0

export DEBIAN_FRONTEND=noninteractive

install_packages() {
    apt-get update -qq
    apt-get install -y --no-install-recommends "$@"
}

# The LLVM archive for this Debian release, then the unversioned tool names clang-format and friends.
add_llvm_archive() {
    local codename
    codename=$(. /etc/os-release && echo "$VERSION_CODENAME")
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /etc/apt/trusted.gpg.d/apt.llvm.org.asc
    echo "deb http://apt.llvm.org/${codename}/ llvm-toolchain-${codename}-${LLVM_VERSION} main" \
        > /etc/apt/sources.list.d/llvm.list
    apt-get update
}

# Point the plain tool names at the pinned LLVM version.
link_llvm_tools() {
    local tool
    for tool in "$@"; do
        ln -sf "/usr/bin/${tool}-${LLVM_VERSION}" "/usr/local/bin/${tool}"
    done
}

role_format() {
    add_llvm_archive
    install_packages "clang-format-${LLVM_VERSION}"
    link_llvm_tools clang-format
}

# Compiler, build system and the libraries of the desktop build.
role_build() {
    install_packages cmake ninja-build g++ pkg-config nlohmann-json3-dev zlib1g-dev ccache \
        libx11-dev libxext-dev libxrandr-dev libxfixes-dev libxi-dev libxcursor-dev libxss-dev \
        libegl-dev libgl-dev libgles-dev libxrender-dev libwayland-dev wayland-protocols \
        libxkbcommon-dev libdbus-1-dev libfreetype-dev libfontconfig-dev
    # Tools the installer, setup version and packaging tests run: the raw LZMA encoder, the archive
    # tools and dpkg-shlibdeps with dpkg-deb for the cpack DEB.
    install_packages xz-utils zstd zip unzip gzip tar git binutils dpkg-dev file
}

# Clang, lld and clang-tidy for the sanitize and tidy presets.
role_llvm() {
    add_llvm_archive
    install_packages "clang-${LLVM_VERSION}" "clang-tidy-${LLVM_VERSION}" "lld-${LLVM_VERSION}" \
        "clang-format-${LLVM_VERSION}" "libclang-rt-${LLVM_VERSION}-dev"
    link_llvm_tools clang clang++ clang-tidy clang-format ld.lld
}

role_mingw64() {
    install_packages cmake ninja-build g++ g++-mingw-w64-x86-64 binutils nlohmann-json3-dev \
        zlib1g-dev ccache
}

role_mingw32() {
    install_packages cmake ninja-build g++ g++-mingw-w64-i686 binutils nlohmann-json3-dev \
        zlib1g-dev ccache libsimde-dev
}

role_linux() {
    role_build
    install_packages binutils
}

# Fetch the Android command line tools and install the named SDK packages under ANDROID_HOME.
android_sdk() {
    mkdir -p "$ANDROID_HOME/cmdline-tools"
    curl -fsSL -o /tmp/android-tools.zip "https://dl.google.com/android/repository/${ANDROID_TOOLS_ZIP}"
    unzip -q /tmp/android-tools.zip -d "$ANDROID_HOME/cmdline-tools"
    rm -rf "$ANDROID_HOME/cmdline-tools/latest"
    mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
    local sdkm="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
    yes | "$sdkm" --licenses >/dev/null || true
    "$sdkm" "$@"
}

# The platform, the build tools and the NDK of the Android build.
role_android() {
    install_packages cmake ninja-build g++ libsimde-dev binutils nlohmann-json3-dev zlib1g-dev \
        ccache default-jdk-headless
    if [ ! -d "$ANDROID_HOME/ndk/$ANDROID_NDK" ] || [ ! -d "$ANDROID_HOME/platforms/$ANDROID_PLATFORM" ] \
        || [ ! -d "$ANDROID_HOME/build-tools/$ANDROID_BUILD_TOOLS" ]; then
        android_sdk "platforms;${ANDROID_PLATFORM}" "build-tools;${ANDROID_BUILD_TOOLS}" "ndk;${ANDROID_NDK}"
    fi
}

# Verification and release tools: the Android build tools for apksigner plus the packagers.
role_release() {
    # xz-utils is the raw LZMA encoder the installer test uses to build its CHD fixtures.
    install_packages cmake ninja-build g++ nlohmann-json3-dev zlib1g-dev ccache gh default-jdk-headless \
        xz-utils
    if [ ! -d "$ANDROID_HOME/build-tools/$ANDROID_BUILD_TOOLS" ]; then
        android_sdk "build-tools;${ANDROID_BUILD_TOOLS}"
    fi
}

main() {
    if [ "$#" -lt 1 ]; then
        echo "usage: ci/deps.sh <role>..." >&2
        return 2
    fi
    local role
    for role in "$@"; do
        case "$role" in
            format | build | llvm | mingw64 | mingw32 | linux | android | release) "role_${role}" ;;
            *) echo "ci/deps.sh: unknown role $role" >&2; return 2 ;;
        esac
    done
}

main "$@"
