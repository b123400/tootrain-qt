#!/bin/bash
# Builds a static Qt for the Linux release, because Qt ships no static binaries.
# Usage: build-qt-static.sh <qt version> <install prefix>
# CI caches the result keyed on this file's hash, so edit it to force a rebuild.
set -euo pipefail
version=$1
prefix=$2

cd "${RUNNER_TEMP:-/tmp}"
curl -fL --retry 3 "https://download.qt.io/official_releases/qt/${version%.*}/$version/single/qt-everywhere-src-$version.tar.xz" | tar -xJ
cd "qt-everywhere-src-$version"

# -no-icu: libicu is versioned per distro and would tie the binary to one release.
./configure -static -release -prefix "$prefix" \
  -submodules qtbase,qttools,qtnetworkauth,qtwebsockets,qthttpserver,qtimageformats \
  -nomake examples -nomake tests \
  -xcb -fontconfig -no-icu \
  -no-feature-designer -no-feature-assistant
cmake --build . --parallel
cmake --install .
