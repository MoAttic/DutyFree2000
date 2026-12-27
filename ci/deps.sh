#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Install what one or more CI roles need inside a Debian container (debian:trixie or debian:forky).
#   ci/deps.sh <role>...
# Roles: base, format, build, llvm, mingw64, mingw32, linux, android, release.
# ci/requirements.txt lists the packages, tools and pins of every role. The whole file is checked first, and a bad
# line or an unknown role stops the run before anything is installed.
# The workflow installs the base role itself, because the checkout needs it before this script exists, and this
# script needs cmake to read ci/requirements.txt.
# The container runs as root, so no sudo is used. LLVM comes from the apt.llvm.org Debian archive.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
ANDROID_HOME=${ANDROID_HOME:-/usr/local/lib/android-sdk}
export DEBIAN_FRONTEND=noninteractive

# Print entries of ci/requirements.txt, one per line. ci/requirements.cmake reads the file and refuses a bad line.
#   requirements apt|llvm|tools ROLE...
#   requirements toolchain NAME
requirements() {
    cmake -P "$ROOT/ci/requirements.cmake" -- "$@"
}

# Add the archive of one LLVM major for this Debian release.
add_llvm_archive() {
    codename=$(. /etc/os-release && echo "$VERSION_CODENAME")
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /etc/apt/trusted.gpg.d/apt.llvm.org.asc
    echo "deb http://apt.llvm.org/${codename}/ llvm-toolchain-${codename}-$1 main" > /etc/apt/sources.list.d/llvm.list
}

# Install the pinned parts of the Android SDK that ANDROID_HOME does not hold yet.
#   android_sdk <platform|build-tools|ndk>...
android_sdk() {
    tools_version=$(requirements toolchain android-cmdline-tools)
    missing=
    for part in "$@"; do
        version=$(requirements toolchain "android-$part")
        folder=$part
        [ "$part" != platform ] || folder=platforms
        [ -d "$ANDROID_HOME/$folder/$version" ] || missing="$missing $folder;$version"
    done
    [ -n "$missing" ] || return 0
    mkdir -p "$ANDROID_HOME/cmdline-tools"
    curl -fsSL -o /tmp/android-tools.zip \
        "https://dl.google.com/android/repository/commandlinetools-linux-${tools_version}_latest.zip"
    unzip -q /tmp/android-tools.zip -d "$ANDROID_HOME/cmdline-tools"
    rm -rf "$ANDROID_HOME/cmdline-tools/latest"
    mv "$ANDROID_HOME/cmdline-tools/cmdline-tools" "$ANDROID_HOME/cmdline-tools/latest"
    sdkmanager="$ANDROID_HOME/cmdline-tools/latest/bin/sdkmanager"
    yes | "$sdkmanager" --licenses > /dev/null
    # The part names hold no blanks, so the list splits into one argument per part.
    # shellcheck disable=SC2086
    "$sdkmanager" $missing
}

if [ "$#" -lt 1 ]; then
    echo "usage: ci/deps.sh <role>..." >&2
    exit 2
fi
packages=$(requirements apt "$@")
llvm_packages=$(requirements llvm "$@")
llvm_tools=$(requirements tools "$@")

if [ -n "$llvm_packages" ]; then
    llvm_version=$(requirements toolchain llvm)
    add_llvm_archive "$llvm_version"
fi
apt-get update -qq
# Package names hold no blanks, so both lists split into one argument per package.
# shellcheck disable=SC2086
apt-get install -y --no-install-recommends $packages $llvm_packages
# Point the plain tool names at the pinned LLVM version.
for tool in $llvm_tools; do
    [ -x "/usr/bin/$tool-$llvm_version" ] || { echo "ci/deps.sh: /usr/bin/$tool-$llvm_version is missing" >&2; exit 1; }
    ln -sf "/usr/bin/$tool-$llvm_version" "/usr/local/bin/$tool"
done
for role in "$@"; do
    case $role in
        android) android_sdk platform build-tools ndk ;;
        release) android_sdk build-tools ;;
    esac
done
