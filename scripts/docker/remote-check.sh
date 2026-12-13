#!/bin/bash
# Builds and tests TView on a remote Linux machine with Docker, so the Mac does not run a VM:
# the Linux build runs the test suite under Xvfb; the Windows build is a MinGW cross-compile (not run).
#   scripts/docker/remote-check.sh user@host [linux|windows|all] [test suite or Suite.test]
# Work goes to ~/tview-wx on the host: src (a copy of this checkout), build-linux, build-mingw.
set -euo pipefail
host=${1:?usage: remote-check.sh user@host [linux|windows|all] [test suite]}
what=${2:-all}
only=${3:-}
repo=$(cd "$(dirname "$0")/../.." && pwd)
dir='~/tview-wx'

ssh "$host" "mkdir -p $dir/src"
rsync -a --delete --exclude .git --exclude '/build*' --exclude /dist --exclude /.build --exclude /.cache \
    --exclude .DS_Store "$repo/" "$host:$dir/src/"

run() { ssh "$host" "cd $dir && $1"; }
# Cached layers make this quick when the Dockerfile has not changed.
image() { run "docker build -q -t $1 -f src/scripts/docker/$2 src/scripts/docker >/dev/null"; }

status=0
if [[ $what == linux || $what == all ]]; then
    image tview-wx-linux linux.Dockerfile
    run "mkdir -p build-linux && docker run --rm -u \$(id -u):\$(id -g) -v \$PWD/src:/src:ro -v \$PWD/build-linux:/build \
        -e HOME=/tmp/home tview-wx-linux bash -c '
        cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=Debug >/build/cmake.log 2>&1 || { tail -30 /build/cmake.log; exit 1; }
        grep \"TView:\" /build/cmake.log || true
        ninja -C /build -k 0 >/build/ninja.log 2>&1; built=\$?
        grep -E \"error:|warning:|undefined reference|FAILED\" /build/ninja.log | head -80
        [ \$built -eq 0 ] || exit \$built
        mkdir -p /tmp/home /tmp/run && chmod 700 /tmp/run
        cd /build && XDG_RUNTIME_DIR=/tmp/run timeout 900 xvfb-run -a ./tview_tests $only 2>&1 | grep -vE \"^PASS\"
        exit \${PIPESTATUS[0]}'" || status=1
fi
if [[ $what == windows || $what == all ]]; then
    image tview-wx-mingw mingw.Dockerfile
    run "mkdir -p build-mingw && docker run --rm -u \$(id -u):\$(id -g) -v \$PWD/src:/src:ro -v \$PWD/build-mingw:/build \
        -e HOME=/tmp tview-wx-mingw bash -c '
        mingw64-cmake -S /src -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release >/build/cmake.log 2>&1 || { tail -30 /build/cmake.log; exit 1; }
        grep \"TView:\" /build/cmake.log || true
        ninja -C /build -k 0 >/build/ninja.log 2>&1; built=\$?
        grep -E \"error:|warning:|undefined reference|FAILED\" /build/ninja.log | head -80
        ls -la /build/*.exe 2>/dev/null
        exit \$built'" || status=1
fi
exit $status
