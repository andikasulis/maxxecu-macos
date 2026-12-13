#!/bin/zsh
# Build the native tools as self-contained universal binaries (arm64 +
# x86_64, macOS 11+), with libusb and libftdi linked in statically, so users
# need neither Homebrew nor Xcode's tools. CI runs this; the results are
# committed in bin/:
#   bin/ftdi-bridge   USB bridge for MTune
#   bin/exe-icon      takes MTune's icon for the launcher
#
#   bridge/build-universal.sh [OUTDIR]      (default bin/)
#
# Needs cmake and the Command Line Tools. Sources are pinned by SHA-256.
emulate -R zsh
setopt err_exit pipe_fail no_unset

LIBUSB_VER=1.0.30
LIBUSB_URL=https://github.com/libusb/libusb/releases/download/v$LIBUSB_VER/libusb-$LIBUSB_VER.tar.bz2
LIBUSB_SHA=fea36f34f9156400209595e300840767ab1a385ede1dc7ee893015aea9c6dbaf
LIBFTDI_VER=1.5
LIBFTDI_URL=https://www.intra2net.com/en/developer/libftdi/download/libftdi1-$LIBFTDI_VER.tar.bz2
LIBFTDI_SHA=7c7091e9c86196148bd41177b4590dccb1510bfe6cea5bf7407ff194482eb049
MIN_MACOS=11.0
ARCHS=(arm64 x86_64)

here=${0:A:h}
outdir=${1:-$here:h/bin}
outdir=${outdir:A}
work=$(mktemp -d)
prefix=$work/prefix
trap 'rm -rf "$work"' EXIT

export MACOSX_DEPLOYMENT_TARGET=$MIN_MACOS
arch_flags=(-arch arm64 -arch x86_64)

fetch() {   # URL SHA -> path
    local url=$1 sha=$2 dest=$work/${1:t} got
    curl -fsSL --retry 3 -o "$dest" "$url"
    got=$(shasum -a 256 "$dest" | cut -d' ' -f1)
    print -u2 "${url:t}: sha256 $got"
    if [[ $got != $sha ]]; then
        print -u2 "checksum mismatch for ${url:t} (want $sha)"
        exit 1
    fi
    print -r -- "$dest"
}

build_libusb() {
    local src
    src=$(fetch "$LIBUSB_URL" "$LIBUSB_SHA")
    tar -xf "$src" -C "$work"
    cd "$work/libusb-$LIBUSB_VER"
    ./configure --prefix="$prefix" --disable-shared --enable-static --disable-dependency-tracking \
        CFLAGS="${arch_flags[*]} -mmacosx-version-min=$MIN_MACOS -O2" >/dev/null
    make -j4 >/dev/null
    make install >/dev/null
}

build_libftdi() {
    local src
    src=$(fetch "$LIBFTDI_URL" "$LIBFTDI_SHA")
    tar -xf "$src" -C "$work"
    mkdir -p "$work/libftdi-build"
    cd "$work/libftdi-build"
    cmake "$work/libftdi1-$LIBFTDI_VER" \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_OSX_ARCHITECTURES="${(j:;:)ARCHS}" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=$MIN_MACOS \
        -DSTATICLIBS=ON -DFTDIPP=OFF -DPYTHON_BINDINGS=OFF -DEXAMPLES=OFF \
        -DFTDI_EEPROM=OFF -DDOCUMENTATION=OFF -DBUILD_TESTS=OFF -DLINK_PYTHON_LIBRARY=OFF \
        -DLIBUSB_INCLUDE_DIR="$prefix/include/libusb-1.0" \
        -DLIBUSB_LIBRARIES="$prefix/lib/libusb-1.0.a" >/dev/null
    make -j4 ftdi1-static >/dev/null
    mkdir -p "$prefix/include/libftdi1"
    cp "$work/libftdi1-$LIBFTDI_VER/src/ftdi.h" "$prefix/include/libftdi1/"
    cp src/libftdi1.a "$prefix/lib/"
}

build_libusb
build_libftdi
mkdir -p "$outdir"
cflags=(-O2 -Wall $arch_flags -mmacosx-version-min=$MIN_MACOS)
cc $cflags -o "$outdir/ftdi-bridge" "$here/ftdi-bridge.c" \
    -I"$prefix/include/libftdi1" -I"$prefix/include/libusb-1.0" \
    "$prefix/lib/libftdi1.a" "$prefix/lib/libusb-1.0.a" \
    -framework IOKit -framework CoreFoundation -framework Security
cc $cflags -o "$outdir/exe-icon" "$here:h/tools/exe-icon.c"
for f in "$outdir"/ftdi-bridge "$outdir"/exe-icon; do
    file "$f"
    otool -L "$f"
done
