# Windows cross-compilation check: MinGW-w64 on Fedora. Fedora's MinGW wxWidgets is 3.0, so wxWidgets 3.2
# is built from source into the MinGW system root. LibRaw is packaged; libheif is not, so HEIC stays out.
FROM fedora:41
RUN dnf install -y --setopt=install_weak_deps=False \
        cmake ninja-build make bzip2 tar curl \
        mingw64-gcc-c++ mingw64-winpthreads-static \
        mingw64-zlib mingw64-libpng mingw64-libjpeg-turbo mingw64-libtiff mingw64-libwebp mingw64-lcms2 \
        mingw64-libarchive mingw64-LibRaw \
    && dnf clean all
ARG WX_VERSION=3.2.6
RUN curl -fsSL -o /tmp/wx.tar.bz2 https://github.com/wxWidgets/wxWidgets/releases/download/v${WX_VERSION}/wxWidgets-${WX_VERSION}.tar.bz2 \
    && mkdir /tmp/wx && tar -xjf /tmp/wx.tar.bz2 -C /tmp/wx --strip-components=1 \
    && mingw64-cmake -S /tmp/wx -B /tmp/wx-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DwxBUILD_SHARED=ON -DwxBUILD_SAMPLES=OFF -DwxBUILD_TESTS=OFF -DwxBUILD_DEMOS=OFF \
        -DwxUSE_ZLIB=sys -DwxUSE_LIBPNG=sys -DwxUSE_LIBJPEG=sys -DwxUSE_LIBTIFF=sys -DwxUSE_EXPAT=builtin \
        -DwxUSE_REGEX=builtin -DwxUSE_NANOSVG=builtin -DwxUSE_LIBLZMA=OFF -DwxUSE_LIBSDL=OFF -DwxUSE_LIBMSPACK=OFF \
        -DwxUSE_WEBVIEW=OFF -DwxUSE_MEDIACTRL=OFF -DwxUSE_STC=OFF -DwxUSE_RICHTEXT=OFF -DwxUSE_PROPGRID=OFF \
        -DwxUSE_RIBBON=OFF -DwxUSE_OPENGL=OFF -DwxUSE_GLCANVAS=OFF \
    && cmake --build /tmp/wx-build && cmake --install /tmp/wx-build \
    && rm -rf /tmp/wx /tmp/wx-build /tmp/wx.tar.bz2
