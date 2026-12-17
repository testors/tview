<p align="center">
  <img src="resources/icons/tview-256.png" width="128" height="128" alt="TView icon">
</p>

<h1 align="center">TView</h1>

<p align="center">Image and comic viewer for macOS · Windows · Linux</p>

<p align="center">
  <img src="docs/screenshot.webp" width="800" alt="TView showing a landscape painting from a folder, fitted to the window">
</p>

TView is a cross-platform image and comic viewer. It pages through images in folders and in ZIP/CBZ, 7z/CB7 and RAR/CBR archives in numeric filename order. It supports two-page, manga and webtoon modes, GIF/APNG/WebP animation playback, shelves (preset folders to copy or move images to), undo, and batch image conversion.

The macOS, Windows and Linux versions are all built from a single C++17/wxWidgets codebase in `src/`.

The user interface is currently in Korean only.

## Download

Get the file for your operating system from [Releases](https://github.com/testors/tview/releases). The builds are not code-signed, so your operating system will warn you the first time you run TView.

| OS | File | Install and first run |
| --- | --- | --- |
| macOS 13 or later (Apple Silicon) | `TView-<version>-macos-arm64.zip` | Unzip it and move `TView.app` to the Applications folder. If it won't open, click "Open Anyway" in System Settings → Privacy & Security. |
| Windows 10 or later (x64) | `TView-<version>-Setup.exe` | If a "Windows protected your PC" window appears, click "More info" → "Run anyway". It installs into your user account without administrator rights. |
| Linux (x86_64) | `TView-<version>-x86_64.AppImage` | Make it executable with `chmod +x` and run it. Requires glibc 2.39 or later (Ubuntu 24.04 or later, for example). |

## Repository layout

| Path | Contents |
| --- | --- |
| `src/core/` | Shared logic with no windows: reading and sorting albums (folders and archives), image decoding, EXIF, file operations, settings storage, shortcut table |
| `src/batch/` | Batch conversion (JPEG, PNG, HEIC, AVIF, TIFF and GIF output, resizing, PSD metadata cleanup, transparent pixel cleanup, PNG compression) |
| `src/ui/` | Viewer window, page layout (`ReaderModel`), on-screen controls, menus, dialogs, batch window |
| `src/platform/` | OS-specific code: trash, desktop, file associations, Explorer and file manager menus, single instance, Finder services |
| `src/cpng/` | PNG optimization C code (LodePNG, ExoQuant) |
| `tests/` | Tests (`tview_tests`) |
| `packaging/` | macOS app bundle, Windows installer, Linux AppImage and desktop file |
| `docs/` | Screenshots used in this README |
| `scripts/docker/` | Scripts for Linux builds and tests and Windows cross-builds on a remote Linux server |

OS-specific files are told apart by name: `_mac.mm` builds only on macOS, `_win.cpp` only on Windows, and `_linux.cpp` only on Linux.

## Supported formats

- Images: JPEG, PNG/APNG, GIF, WebP, TIFF, PSD/PSB, BMP, ICO, TGA, PNM, PCX, XPM
- HEIC/HEIF/AVIF with libheif, and camera RAW (CR2, CR3, NEF, ARW, DNG and more) with LibRaw
- Archives: ZIP/CBZ, 7z/CB7, RAR/CBR (libarchive)

Images are decoded to 8-bit RGB with alpha. With lcms2, images that carry an ICC profile are converted to sRGB.

## Building

Requirements: CMake 3.21 or later, a C++17 compiler, wxWidgets 3.2 or later, libarchive, zlib, libjpeg(-turbo), libtiff, libwebp. Optional: libheif, LibRaw, lcms2 (without them only the matching features are left out; you can also turn them off with options such as `-DTVIEW_WITH_LIBHEIF=OFF`).

### macOS

```sh
brew install cmake ninja wxwidgets libarchive jpeg-turbo libtiff webp libheif libraw little-cms2
prefix="$(brew --prefix libarchive);$(brew --prefix jpeg-turbo)"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$prefix"
cmake --build build
./build/tview_tests
cmake --install build --prefix dist      # dist/TView.app: bundles the required libraries and signs ad hoc
```

Settings are stored in `~/Library/Preferences/TView Preferences`. Homebrew libraries are built for the macOS version of the Mac they are installed on, so a bundle built this way runs only on that version or later. Homebrew's libheif also links the x265 encoder (the install step warns about it).

Release builds compile the dependencies with vcpkg for macOS 13 and include only the decoders (libde265, dav1d) in libheif. The script below installs the libraries, builds, runs the tests and creates `build-macos/TView-<version>-macos-<arch>.zip` in one go. vcpkg's meson needs Python 3.10 or later.

```sh
git clone https://github.com/microsoft/vcpkg ~/vcpkg && ~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
packaging/macos/build-macos.sh ~/vcpkg
```

### Linux

```sh
sudo apt install cmake ninja-build g++ libwxgtk3.2-dev libarchive-dev zlib1g-dev libjpeg-turbo8-dev \
    libtiff-dev libwebp-dev libheif-dev libraw-dev liblcms2-dev xvfb
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
xvfb-run -a ./build/tview_tests              # under Xvfb when there is no display
packaging/linux/build-appimage.sh build      # TView-<version>-<arch>.AppImage
```

### Windows

With Visual Studio 2022, vcpkg and Inno Setup 6 installed, the script below installs the dependencies, builds, runs the tests and creates the installer in one go. libheif is built without x265, with only the decoders (libde265, dav1d).

```powershell
packaging\windows\build-windows.ps1 -Vcpkg C:\vcpkg
```

### Checking on a remote server

Instead of running virtual machines on a Mac, you can run the Linux build and tests (under Xvfb) and a MinGW cross-build for Windows on a Linux server with Docker. The working folder on the server is `~/tview-wx`. The Windows build is only compiled, not run.

```sh
scripts/docker/remote-check.sh user@host              # both linux and windows
scripts/docker/remote-check.sh user@host linux Viewer # only the Viewer tests on Linux
```

The GitHub Actions configuration is in `.github/workflows/ci.yml`.

## Tests

`tview_tests` runs every test. Pass a group (`Core`, `Codec`, `Viewer`, `Batch`, `Optimization`, `Platform`) or `Group.Name` as an argument to run only that. Test files are generated in code, and settings are saved to a temporary file, so your own settings are left untouched. The trash tests move files to the real trash and then restore them.

## Differences between operating systems

Menus, shortcuts, view modes, file operations and batch options are the same everywhere. The following differ.

| | macOS | Windows | Linux |
| --- | --- | --- | --- |
| Modifier keys | `⌘` variants of shortcuts also work; `⌥` is Option | `⌥` is `Alt`; the base key with the same action replaces `⌘` variants | Same as Windows |
| Menus | Menu bar at the top of the screen + in-window menu | In-window menu | In-window menu |
| Batch entry point | Finder services | Explorer right-click menu (added from Preferences, 환경 설정) | File manager menu (added from Preferences, 환경 설정) |
| File associations | Change the default app from inside TView | Register, then choose it in Windows Settings | Change the default app from inside TView |
| Trash | Finder Trash | Recycle Bin (deletes immediately if it is turned off) | freedesktop trash |
| Map view | Maps app (Apple Maps) | OpenStreetMap (browser) | OpenStreetMap (browser) |

## Releases

Bump `project(TView VERSION …)` in `CMakeLists.txt`, commit, and push a tag with the same version. CI then builds and tests all three versions, creates a GitHub release and uploads the files. If the tag and the version differ, no release is created.

```sh
git tag v2.0.2
git push origin v2.0.2
```

## License

TView is distributed under the GNU General Public License 3.0 or later (GPL-3.0-or-later). The full text is in [`LICENSE`](LICENSE).

Notices for LodePNG and ExoQuant in `src/cpng/vendor/` are in [`resources/ThirdPartyNotices.txt`](resources/ThirdPartyNotices.txt). Licenses for the libraries shipped with the release builds are included in each package: `TView.app/Contents/Resources/licenses` on macOS, `licenses` in the install folder on Windows, and under `usr/share/doc` in the Linux AppImage.
