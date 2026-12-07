#!/bin/sh
set -eu

tiff_version=4.7.2
tiff_sha256=672bd7d10aee4606171afb864f3570b83340f6a33e2c186dc0512f7145ffdf6a
# Apple clang raises the arm64 slice's minimum to macOS 11.0.
release_flags='-arch arm64 -arch x86_64 -mmacosx-version-min=10.15 -O2'

mkdir -p "$BUILD" "$DIST"
scratch=$(mktemp -d "$BUILD/release.XXXXXX")
trap 'rm -rf "$scratch"' EXIT

archive=$TIFF_ARCHIVE
if [ -z "$archive" ]; then
    archive="$scratch/tiff-$tiff_version.tar.gz"
    curl --fail --location --silent --show-error --proto '=https' --proto-redir '=https' \
        --output "$archive" "https://download.osgeo.org/libtiff/tiff-$tiff_version.tar.gz"
fi
digest=$(shasum -a 256 -- "$archive")
if [ "${digest%% *}" != "$tiff_sha256" ]; then
    printf 'LibTIFF %s archive failed its SHA-256 check.\n' "$tiff_version" >&2
    exit 1
fi

tiff_source="$scratch/tiff-$tiff_version"
tiff_build="$scratch/libtiff"
tar -xzf "$archive" -C "$scratch"
mkdir "$tiff_build"

printf 'Building universal LibTIFF %s with the TIFF codecs Profiling Print supports.\n' "$tiff_version"
if ! (
    cd "$tiff_build" &&
    CC=/usr/bin/clang CFLAGS="$release_flags" "../tiff-$tiff_version/configure" \
        --disable-shared --enable-static --disable-cxx \
        --disable-tools --disable-tests --disable-contrib --disable-docs --without-x \
        --enable-packbits --enable-lzw --enable-zlib \
        --disable-ccitt --disable-thunder --disable-next --disable-logluv --disable-mdi \
        --disable-libdeflate --disable-pixarlog --disable-jpeg --disable-jbig --disable-lerc \
        --disable-lzma --disable-zstd --disable-webp &&
    "$MAKE" -C libtiff libtiff.la
) >"$scratch/libtiff.log" 2>&1; then
    cat "$scratch/libtiff.log" >&2
    exit 1
fi

app_build="$scratch/app"
"$MAKE" mac check BUILD="$app_build" CC=/usr/bin/clang CFLAGS="$release_flags" \
    TIFF_CFLAGS="-I$tiff_source/libtiff -I$tiff_build/libtiff" \
    TIFF_LIBS="$tiff_build/libtiff/.libs/libtiff.a" TIFF_LICENSE="$tiff_source/LICENSE.md"

app="$app_build/Profiling Print.app"
version=$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$app/Contents/Info.plist")
filename="Profiling-Print-$version-macOS.zip"
for binary in ProfilingPrint profiling-print; do
    lipo -verify_arch arm64 "$app/Contents/MacOS/$binary"
    lipo -verify_arch x86_64 "$app/Contents/MacOS/$binary"
done
codesign --verify --deep --strict "$app"
ditto -c -k --keepParent --norsrc "$app" "$scratch/$filename"
mv -f "$scratch/$filename" "$DIST/$filename"
printf 'Release ZIP written to %s\n' "$DIST/$filename"
