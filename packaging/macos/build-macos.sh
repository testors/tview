#!/usr/bin/env bash
# Builds, tests and packages TView for macOS, as packaging/windows/build-windows.ps1 does for Windows:
# the libraries from vcpkg, built for macOS 13 and later (libheif with its decoders only: libde265
# for HEIC and dav1d for AVIF, without the GPL x265 encoder), a Release build, the tests, TView.app
# with its libraries through `cmake --install`, and a zip of it in the build folder.
#   packaging/macos/build-macos.sh [vcpkg-root]
# Environment: VCPKG_ROOT when no folder is given, BUILD_DIR (default build-macos), ARCH (arm64 or
# x86_64, default this Mac's) and SKIP_TESTS=1.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source_dir="$(cd "$here/../.." && pwd)"
vcpkg="${1:-${VCPKG_ROOT:-}}"
if [ -z "$vcpkg" ]; then
    echo "Pass the vcpkg folder or set VCPKG_ROOT." >&2
    exit 1
fi
vcpkg="$(cd "$vcpkg" && pwd)"
build_dir="${BUILD_DIR:-$source_dir/build-macos}"
arch="${ARCH:-$(uname -m)}"
case "$arch" in
    arm64) triplet=arm64-osx-tview ;;
    x86_64) triplet=x64-osx-tview ;;
    *) echo "Unknown architecture: $arch" >&2; exit 1 ;;
esac
version="$(sed -n 's/^project(TView VERSION \([0-9.]*\).*/\1/p' "$source_dir/CMakeLists.txt")"

# vcpkg refuses a binary cache folder that does not exist yet.
if [ -n "${VCPKG_DEFAULT_BINARY_CACHE:-}" ]; then mkdir -p "$VCPKG_DEFAULT_BINARY_CACHE"; fi
"$vcpkg/vcpkg" install --triplet "$triplet" --overlay-triplets="$here/triplets" \
    wxwidgets libarchive libjpeg-turbo tiff libwebp lcms libraw zlib 'libheif[core,libde265,dav1d]'

cmake -S "$source_dir" -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_TOOLCHAIN_FILE=$vcpkg/scripts/buildsystems/vcpkg.cmake" \
    "-DVCPKG_TARGET_TRIPLET=$triplet" "-DCMAKE_OSX_ARCHITECTURES=$arch"
cmake --build "$build_dir"
if [ "${SKIP_TESTS:-}" != 1 ]; then
    (cd "$build_dir" && ./tview_tests)
fi

dist="$build_dir/dist"
rm -rf "$dist"
cmake --install "$build_dir" --prefix "$dist"
app="$dist/TView.app"
if compgen -G "$app/Contents/Frameworks/libx265*" > /dev/null; then
    echo "error: the GPL x265 encoder was bundled" >&2
    exit 1
fi
# Every binary in the bundle has to load on macOS 13.
find "$app/Contents/MacOS" "$app/Contents/Frameworks" -type f | while read -r binary; do
    minos="$(otool -l "$binary" | awk '/LC_BUILD_VERSION/ { found = 1 } found && $1 == "minos" { print $2; exit }')"
    if [ -n "$minos" ] && [ "${minos%%.*}" -gt 13 ]; then
        echo "error: $binary needs macOS $minos" >&2
        exit 1
    fi
done

zip="$build_dir/TView-$version-macos-$arch.zip"
rm -f "$zip"
ditto -c -k --keepParent "$app" "$zip"
echo "$zip"
