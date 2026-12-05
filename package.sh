#!/bin/bash
set -e

PACKAGE_NAME="disk-usage"
VERSION="0.1.0"
ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
MAINTAINER="Vaxp"
DESCRIPTION="Interactive Sunburst Disk Usage Analyzer for VAXP OS (ENKI UI Framework)"

BUILD_DIR="build-pkg"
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

cat <<'EOF' > "$PKG_DIR/DEBIAN/postinst"
#!/bin/sh
set -e
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
exit 0
EOF

cat <<'EOF' > "$PKG_DIR/DEBIAN/postrm"
#!/bin/sh
set -e
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -f -t /usr/share/icons/hicolor >/dev/null 2>&1 || true
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database /usr/share/applications >/dev/null 2>&1 || true
fi
exit 0
EOF
chmod 0755 "$PKG_DIR/DEBIAN/postinst" "$PKG_DIR/DEBIAN/postrm"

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

