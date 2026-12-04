#!/bin/bash
set -e

PACKAGE_NAME="clock"
VERSION="0.1.0"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
MAINTAINER="Vaxp"
DESCRIPTION="World Clock, Alarms, Stopwatch, and Timers for VAXP OS (ENKI UI Framework)"

BUILD_DIR="build"
PKG_DIR="${PACKAGE_NAME}_${VERSION}_${ARCH}"

echo "Cleaning up old package directories..."
rm -rf "$PKG_DIR"
rm -f "${PKG_DIR}.deb"

echo "Setting up package directory structure..."
mkdir -p "$PKG_DIR/DEBIAN"

echo "Creating control file..."
cat <<EOF > "$PKG_DIR/DEBIAN/control"
Package: $PACKAGE_NAME
Version: $VERSION
Section: utils
Priority: optional
Architecture: $ARCH
Maintainer: $MAINTAINER <maintainer@vaxp.com>
Description: $DESCRIPTION
Depends: libc6, libdbus-1-3
EOF

echo "Building the project..."
if [ ! -d "$BUILD_DIR" ]; then
    meson setup "$BUILD_DIR" --prefix=/usr --buildtype=release
else
    meson configure "$BUILD_DIR" --prefix=/usr --buildtype=release
fi
ninja -C "$BUILD_DIR"

echo "Installing to package directory..."
rm -f "$BUILD_DIR/meson-logs/install-log.txt"
DESTDIR="$(pwd)/$PKG_DIR" ninja -C "$BUILD_DIR" install

echo "Building Debian package..."
dpkg-deb --build "$PKG_DIR"

echo "Cleaning up..."
rm -rf "$PKG_DIR"

echo "Done! Package ${PKG_DIR}.deb created."

