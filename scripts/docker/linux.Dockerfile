# Linux build and test environment: Ubuntu 24.04 with wxGTK 3.2 and the image libraries.
#   scripts/docker/remote-check.sh builds it on a remote Docker host.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake ninja-build pkg-config file \
        libwxgtk3.2-dev libarchive-dev libjpeg-turbo8-dev libtiff-dev libwebp-dev liblcms2-dev \
        libheif-dev libheif-plugin-libde265 libheif-plugin-aomenc libheif-plugin-dav1d libraw-dev zlib1g-dev \
        xvfb xauth xdg-utils desktop-file-utils shared-mime-info fonts-dejavu-core librsvg2-common libglib2.0-bin gir1.2-gtk-3.0 curl ca-certificates \
    && rm -rf /var/lib/apt/lists/*
