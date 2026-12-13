#!/usr/bin/env bash
# Builds TView-<version>-<arch>.AppImage with linuxdeploy and its GTK plugin.
#   packaging/linux/build-appimage.sh [build-dir]
# Reuses build-dir when it is already configured (CI builds and tests there first).
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source_dir="$(cd "$here/../.." && pwd)"
build_dir="$(realpath -m "${1:-$source_dir/build-appimage}")"
tools="${TOOLS_DIR:-$build_dir/tools}"
appdir="$build_dir/AppDir"
arch="$(uname -m)"
version="$(sed -n 's/^project(TView VERSION \([0-9.]*\).*/\1/p' "$source_dir/CMakeLists.txt")"

cmake -S "$source_dir" -B "$build_dir" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build "$build_dir" --target tview
rm -rf "$appdir"
DESTDIR="$appdir" cmake --install "$build_dir"

mkdir -p "$tools"
fetch() {
    [ -x "$tools/$1" ] && return
    curl -fsSL -o "$tools/$1" "$2"
    chmod +x "$tools/$1"
}
fetch "linuxdeploy-$arch.AppImage" "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-$arch.AppImage"
fetch linuxdeploy-plugin-gtk.sh "https://raw.githubusercontent.com/linuxdeploy/linuxdeploy-plugin-gtk/master/linuxdeploy-plugin-gtk.sh"
export PATH="$tools:$PATH"
# CI runners and containers have no FUSE.
export APPIMAGE_EXTRACT_AND_RUN=1
# wxGTK 3.2 uses GTK 3.
export DEPLOY_GTK_VERSION=3

extra=()
# libheif loads its decoders as plugins. Ship the libde265 (HEIC) and dav1d (AVIF) decoders only;
# the GPL x265 encoder stays out.
heif_plugins="$(pkg-config --variable=libdir libheif 2>/dev/null || true)/libheif/plugins"
if [ -d "$heif_plugins" ]; then
    mkdir -p "$appdir/usr/lib/libheif/plugins" "$appdir/apprun-hooks"
    for plugin in libheif-libde265.so libheif-dav1d.so; do
        if [ -f "$heif_plugins/$plugin" ]; then
            cp "$heif_plugins/$plugin" "$appdir/usr/lib/libheif/plugins/"
            extra+=(--deploy-deps-only "$appdir/usr/lib/libheif/plugins/$plugin")
        fi
    done
    echo 'export LIBHEIF_PLUGIN_PATH="$APPDIR/usr/lib/libheif/plugins"' > "$appdir/apprun-hooks/libheif-plugins.sh"
fi

linuxdeploy-"$arch".AppImage --appdir "$appdir" \
    --executable "$appdir/usr/bin/tview" \
    --desktop-file "$appdir/usr/share/applications/tview.desktop" \
    --icon-file "$appdir/usr/share/icons/hicolor/256x256/apps/tview.png" \
    ${extra[@]+"${extra[@]}"} --plugin gtk

if compgen -G "$appdir/usr/lib/libx265*" > /dev/null; then
    echo "error: the GPL x265 encoder was bundled" >&2
    exit 1
fi

# The licenses of the bundled libraries: the copyright file of each library's Debian package, under
# usr/share/doc as the system keeps them.
if command -v dpkg > /dev/null; then
    licenses=0
    while IFS= read -r library; do
        package="$(dpkg -S "*/$(basename "$library")" 2>/dev/null | head -n 1 | cut -d: -f1 || true)"
        copyright="/usr/share/doc/$package/copyright"
        if [ -n "$package" ] && [ -f "$copyright" ] && [ ! -f "$appdir$copyright" ]; then
            mkdir -p "$appdir/usr/share/doc/$package"
            cp -L "$copyright" "$appdir$copyright"
            licenses=$((licenses + 1))
        fi
    done < <(find "$appdir/usr/lib" -name '*.so*' \( -type f -o -type l \))
    echo "Copied the licenses of $licenses library packages"
else
    echo "warning: no dpkg, so the licenses of the bundled libraries are missing" >&2
fi

cd "$build_dir"
LDAI_OUTPUT="TView-$version-$arch.AppImage" OUTPUT="TView-$version-$arch.AppImage" LDAI_NO_APPSTREAM=1 NO_APPSTREAM=1 \
    linuxdeploy-"$arch".AppImage --appdir "$appdir" --output appimage
echo "$build_dir/TView-$version-$arch.AppImage"
