<p align="center">
  <img src="resources/icons/tview-256.png" width="128" height="128" alt="TView 아이콘">
</p>

<h1 align="center">TView</h1>

<p align="center">macOS · Windows · Linux 이미지·만화 뷰어</p>

<p align="center">
  <img src="docs/screenshot.webp" width="800" alt="TView 화면: 폴더 속 풍경 그림을 창에 맞춰 보는 모습">
</p>

멀티플랫폼 이미지·만화 뷰어입니다. 폴더와 ZIP·CBZ, 7z·CB7, RAR·CBR 안의 그림을 파일명 숫자 순서로 넘겨 보고, 두 장 보기·만화 보기·웹툰 보기, GIF·APNG·WebP 애니메이션 재생, 사진 보관함, 되돌리기, 이미지 일괄 변환을 지원합니다.

macOS, Windows, Linux 판 모두 `src/`의 C++17·wxWidgets 코드 하나로 빌드합니다.

## 내려받기

[Releases](https://github.com/testors/tview/releases)에서 운영체제에 맞는 파일을 받습니다. 코드 서명을 하지 않은 판이라 처음 실행할 때 운영체제가 경고합니다.

| 운영체제 | 파일 | 설치와 첫 실행 |
| --- | --- | --- |
| macOS 13 이상 (Apple Silicon) | `TView-<버전>-macos-arm64.zip` | 압축을 풀어 `TView.app`을 응용 프로그램 폴더로 옮깁니다. 열리지 않으면 시스템 설정 → 개인정보 보호 및 보안에서 "그래도 열기"를 누릅니다. |
| Windows 10 이상 (x64) | `TView-<버전>-Setup.exe` | "Windows의 PC 보호" 창이 뜨면 "추가 정보" → "실행"을 누릅니다. 관리자 권한 없이 사용자 계정에 설치됩니다. |
| Linux (x86_64) | `TView-<버전>-x86_64.AppImage` | `chmod +x`로 실행 권한을 주고 실행합니다. Ubuntu 24.04 이후처럼 glibc 2.39 이상인 배포판에서 동작합니다. |

## 저장소 구성

| 경로 | 내용 |
| --- | --- |
| `src/core/` | 창이 없는 공통 로직. 앨범(폴더·압축 파일) 읽기와 정렬, 이미지 디코딩, EXIF, 파일 작업, 설정 저장, 단축키 표 |
| `src/batch/` | 일괄 변환 (JPEG·PNG·HEIC·AVIF·TIFF·GIF 출력, 크기 조정, PSD 메타데이터 정리, 투명 픽셀 정리, PNG 압축) |
| `src/ui/` | 뷰어 창, 화면 배치(`ReaderModel`), 화면 위 조작 버튼, 메뉴, 대화상자, 일괄 처리 창 |
| `src/platform/` | 운영체제별 코드. 휴지통, 바탕 화면, 파일 연결, 탐색기·파일 관리자 메뉴, 단일 실행, Finder 서비스 |
| `src/cpng/` | PNG 최적화 C 코드 (LodePNG, ExoQuant) |
| `tests/` | 테스트 (`tview_tests`) |
| `packaging/` | macOS 앱 번들, Windows 설치 파일, Linux AppImage·데스크톱 파일 |
| `docs/` | README에 쓰는 스크린샷 |
| `scripts/docker/` | 원격 Linux 서버에서 Linux 빌드·테스트와 Windows 교차 빌드를 하는 스크립트 |

운영체제별 파일은 이름으로 구분합니다. `_mac.mm`은 macOS, `_win.cpp`는 Windows, `_linux.cpp`는 Linux에서만 빌드됩니다.

## 지원 형식

- 이미지: JPEG, PNG·APNG, GIF, WebP, TIFF, PSD·PSB, BMP, ICO, TGA, PNM, PCX, XPM
- libheif가 있으면 HEIC·HEIF·AVIF, LibRaw가 있으면 카메라 RAW (CR2·CR3·NEF·ARW·DNG 등)
- 압축 파일: ZIP·CBZ, 7z·CB7, RAR·CBR (libarchive)

이미지는 8비트 RGB와 알파로 디코딩합니다. lcms2가 있으면 ICC 프로필이 들어 있는 이미지를 sRGB로 변환합니다.

## 빌드

필요한 것: CMake 3.21 이상, C++17 컴파일러, wxWidgets 3.2 이상, libarchive, zlib, libjpeg(-turbo), libtiff, libwebp. 선택: libheif, LibRaw, lcms2 (없으면 해당 기능만 빠집니다. `-DTVIEW_WITH_LIBHEIF=OFF` 등으로 끌 수도 있습니다).

### macOS

```sh
brew install cmake ninja wxwidgets libarchive jpeg-turbo libtiff webp libheif libraw little-cms2
prefix="$(brew --prefix libarchive);$(brew --prefix jpeg-turbo)"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$prefix"
cmake --build build
./build/tview_tests
cmake --install build --prefix dist      # dist/TView.app: 필요한 라이브러리를 넣고 ad hoc 서명
```

설정은 `~/Library/Preferences/TView Preferences`에 저장됩니다. Homebrew 라이브러리는 지금 맥의 macOS 버전용으로 빌드되어 있어, 이렇게 만든 번들은 그 버전 이상에서만 실행됩니다. 또 Homebrew의 libheif는 x265 인코더를 링크합니다 (설치 단계가 경고합니다).

배포판은 의존 라이브러리를 vcpkg로 macOS 13용으로 빌드하고, libheif에는 디코더(libde265, dav1d)만 넣습니다. 아래 스크립트가 라이브러리 설치, 빌드, 테스트, `build-macos/TView-<버전>-macos-<아키텍처>.zip` 생성을 한 번에 합니다. vcpkg의 meson은 Python 3.10 이상이 필요합니다.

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
xvfb-run -a ./build/tview_tests              # 화면이 없으면 Xvfb에서
packaging/linux/build-appimage.sh build      # TView-<버전>-<아키텍처>.AppImage
```

### Windows

Visual Studio 2022, vcpkg, Inno Setup 6이 있으면 아래 스크립트가 의존 라이브러리 설치, 빌드, 테스트, 설치 파일 생성을 한 번에 합니다. libheif는 x265 없이 디코더(libde265, dav1d)만 넣습니다.

```powershell
packaging\windows\build-windows.ps1 -Vcpkg C:\vcpkg
```

### 원격 서버에서 확인

맥에서 가상 머신을 돌리지 않고, Docker가 있는 Linux 서버에서 Linux 빌드와 테스트(Xvfb), MinGW Windows 교차 빌드를 합니다. 작업 폴더는 서버의 `~/tview-wx`입니다. Windows 판은 빌드까지만 확인하며 실행하지 않습니다.

```sh
scripts/docker/remote-check.sh user@host              # linux와 windows 모두
scripts/docker/remote-check.sh user@host linux Viewer # Linux에서 Viewer 테스트만
```

GitHub Actions 설정은 `.github/workflows/ci.yml`에 있습니다.

## 테스트

`tview_tests`는 모든 테스트를 실행하고, 인자로 묶음(`Core`, `Codec`, `Viewer`, `Batch`, `Optimization`, `Platform`) 또는 `묶음.이름`을 주면 그것만 실행합니다. 테스트용 파일은 코드로 만들고, 설정은 임시 파일에 저장하므로 사용자 설정을 건드리지 않습니다. 휴지통 테스트는 실제 휴지통으로 옮긴 뒤 되돌립니다.

## 운영체제별 차이

메뉴, 단축키, 보기 모드, 파일 작업, 일괄 처리 옵션은 같습니다. 다음이 다릅니다.

| 항목 | macOS | Windows | Linux |
| --- | --- | --- | --- |
| 수정 키 | `⌘` 변형 단축키도 동작, `⌥`는 option | `⌥`는 `Alt`, `⌘` 변형 대신 같은 동작의 기본 키 | Windows와 같음 |
| 메뉴 | 화면 위 메뉴 막대 + 창 안 메뉴 | 창 안 메뉴 | 창 안 메뉴 |
| 일괄 처리 진입 | Finder 서비스 | 탐색기 오른쪽 클릭 메뉴 (환경 설정에서 추가) | 파일 관리자 메뉴 (환경 설정에서 추가) |
| 파일 연결 | 앱 안에서 기본 앱 변경 | 등록 후 Windows 설정에서 선택 | 앱 안에서 기본 앱 변경 |
| 휴지통 | Finder 휴지통 | 휴지통 (꺼져 있으면 바로 삭제) | freedesktop 휴지통 |
| 지도 보기 | 지도 앱 (Apple 지도) | OpenStreetMap (브라우저) | OpenStreetMap (브라우저) |

## 릴리스

`CMakeLists.txt`의 `project(TView VERSION …)`를 올려 커밋한 뒤 같은 버전의 태그를 푸시하면, CI가 세 운영체제 판을 빌드·테스트하고 GitHub 릴리스를 만들어 파일을 올립니다. 태그와 버전이 다르면 릴리스를 만들지 않습니다.

```sh
git tag v2.0.2
git push origin v2.0.2
```

## 라이선스

TView는 GNU General Public License 3.0 이상(GPL-3.0-or-later)으로 배포합니다. 전문은 [`LICENSE`](LICENSE)에 있습니다.

`src/cpng/vendor/`의 LodePNG와 ExoQuant 고지는 [`resources/ThirdPartyNotices.txt`](resources/ThirdPartyNotices.txt)에 있습니다. 배포판에 함께 들어가는 라이브러리의 라이선스는 패키지 안에 있습니다. macOS는 `TView.app/Contents/Resources/licenses`, Windows는 설치 폴더의 `licenses`, Linux AppImage는 `usr/share/doc` 아래입니다.
