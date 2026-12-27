#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Install what one or more CI roles need inside a Debian container (debian:trixie or debian:forky).
#   ci/deps.sh <role>...
# Roles: base, format, build, llvm, mingw64, mingw32, linux, android, release.
# ci/requirements.txt lists the packages, tools and pins of every role. The whole file is checked first, and a bad
# line or an unknown role stops the run before anything is installed.
# The workflow installs the base role itself, because the checkout needs it before this script exists.
# The container runs as root, so no sudo is used. LLVM comes from the apt.llvm.org Debian archive.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
ANDROID_HOME=${ANDROID_HOME:-/usr/local/lib/android-sdk}
export DEBIAN_FRONTEND=noninteractive

# Print entries of ci/requirements.txt, one per line and each once, in file order.
#   requirements apt ROLE...      the Debian packages of the roles
#   requirements llvm ROLE...     the apt.llvm.org packages that carry the LLVM tools of the roles
#   requirements tools ROLE...    the LLVM tools of the roles that need an unversioned name
#   requirements toolchain NAME   the pinned version
requirements() {
    query=$1
    shift
    LC_ALL=C awk -v query="$query" -v wanted="$*" '
    function bad(why) { printf "ci/requirements.txt: line %d: %s\n", NR, why > "/dev/stderr"; failed = 1 }
    function add(kind, value) { count++; kinds[count] = kind; roles[count] = $1; values[count] = value; known[$1] = 1 }
    # The apt.llvm.org package that carries a tool or runtime, with @ for the LLVM major.
    function carrier(tool) {
        if (tool == "clang" || tool == "clang++") return "clang-@"
        if (tool == "clang-tidy" || tool == "clang-format") return tool "-@"
        if (tool == "ld.lld") return "lld-@"
        if (tool == "llvm-ar" || tool == "llvm-ranlib" || tool == "llvm-strip") return "llvm-@"
        if (tool == "libclang-rt") return "libclang-rt-@-dev"
        return ""
    }
    /\r/ { bad("CR line ending"); next }
    /[^ -~]/ { bad("a tab or a character outside ASCII"); next }
    { sub(/(^| +)#.*$/, "") }
    NF == 0 { next }
    NF != 3 { bad("expected role kind item"); next }
    $1 !~ /^[a-z][a-z0-9_-]*$/ { bad("bad role " $1); next }
    ($1, $2, $3) in seen { bad("listed twice: " $1 " " $2 " " $3); next }
    { seen[$1, $2, $3] = 1 }
    $2 == "apt" {
        if ($3 ~ /^[a-z0-9][a-z0-9+.-]+$/) add("apt", $3)
        else bad("bad package name " $3)
        next
    }
    $2 == "llvm" {
        if (carrier($3) == "") { bad("unknown LLVM tool " $3); next }
        add("llvm", carrier($3))
        if ($3 != "libclang-rt") add("tools", $3)
        next
    }
    $2 == "toolchain" || $2 == "dep" {
        name = substr($3, 1, index($3, "=") - 1)
        commit = $3
        sub(/^.*@/, "", commit)
        if ($2 == "toolchain" && $3 !~ /^[a-z][a-z-]*=[a-z0-9][a-z0-9.-]*$/) { bad("expected name=version, got " $3); next }
        if ($2 == "dep" && ($3 !~ /^[A-Za-z][A-Za-z0-9_]*=https:\/\/[^@]+@[0-9a-f]+$/ || length(commit) != 40)) {
            bad("expected name=repository@commit, got " $3)
            next
        }
        if (($2, name) in pinned) { bad("pinned twice: " name); next }
        pinned[$2, name] = substr($3, index($3, "=") + 1)
        next
    }
    # A program the machine of a build must hold. The build scheduler reads it, and nothing is installed for it.
    $2 == "tool" {
        if ($3 !~ /^[a-z][a-z0-9+-]*$/) bad("bad tool name " $3)
        next
    }
    { bad("unknown kind " $2) }
    END {
        if (failed) exit 1
        if (query == "toolchain") {
            if (!((query, wanted) in pinned)) { print "ci/requirements.txt: no toolchain pin " wanted > "/dev/stderr"; exit 1 }
            print pinned[query, wanted]
            exit 0
        }
        total = split(wanted, want, " ")
        for (w = 1; w <= total; w++) {
            if (!(want[w] in known)) { print "ci/deps.sh: unknown role " want[w] > "/dev/stderr"; exit 1 }
            chosen[want[w]] = 1
        }
        for (i = 1; i <= count; i++) {
            if (kinds[i] != query || !(roles[i] in chosen)) continue
            value = values[i]
            if (query == "llvm") {
                if (!(("toolchain", "llvm") in pinned)) { print "ci/requirements.txt: no toolchain pin llvm" > "/dev/stderr"; exit 1 }
                sub(/@/, pinned["toolchain", "llvm"], value)
            }
            if (value in printed) continue
            printed[value] = 1
            print value
        }
    }' "$ROOT/ci/requirements.txt"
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
