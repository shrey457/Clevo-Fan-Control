#!/usr/bin/env bash
# Builds .deb, .rpm, .pkg.tar.zst, and .tar.gz for Fan Control v2.0.0 (pure C + GTK4)
set -e

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$DIR"

PKG="fan-control"
VER="2.0.0"
REL="1"
DEB_ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
RPM_ARCH="$(uname -m)"

echo "==> 1. Compiling native C binaries..."
make clean
make all
strip fan-control fan-gui 2>/dev/null || true

rm -rf "$DIR/dist" "$DIR/build"
mkdir -p "$DIR/dist" "$DIR/build"

# Stage /usr tree once
STAGE="$DIR/build/stage"
make DESTDIR="$STAGE" PREFIX=/usr install

# ── 2. Debian / Ubuntu / Mint (.deb) ─────────────────────────────────────────
echo "==> 2. Building .deb package..."
DEB_ROOT="$DIR/build/deb"
mkdir -p "$DEB_ROOT/DEBIAN"
cp -a "$STAGE/." "$DEB_ROOT/"
cat <<EOF > "$DEB_ROOT/DEBIAN/control"
Package: ${PKG}
Version: ${VER}
Section: utils
Priority: optional
Architecture: ${DEB_ARCH}
Depends: libgtk-4-1, libcap2-bin, pkexec | policykit-1
Maintainer: Shreyash <https://github.com/shrey457>
Homepage: https://github.com/shrey457/Clevo-Fan-Control
Description: Native C/GTK4 EC fan control utility for Clevo and Acer laptops
 Fast, lightweight Embedded Controller (EC) thermal dashboard and CLI with
 live CPU/GPU arc gauges, 60-second trend chart, curve editor, and Zero-RPM
 quiet mode. Works across GNOME, KDE Plasma, Cinnamon, XFCE, and Wayland.
EOF
cp -f "$DIR/packaging/postinst" "$DEB_ROOT/DEBIAN/postinst"
cp -f "$DIR/packaging/prerm"    "$DEB_ROOT/DEBIAN/prerm"
cp -f "$DIR/packaging/postrm"   "$DEB_ROOT/DEBIAN/postrm"
chmod 755 "$DEB_ROOT/DEBIAN" "$DEB_ROOT/DEBIAN/postinst" "$DEB_ROOT/DEBIAN/prerm" "$DEB_ROOT/DEBIAN/postrm"
chmod 644 "$DEB_ROOT/DEBIAN/control"
find "$DEB_ROOT/usr" -type d -exec chmod 755 {} +
dpkg-deb --root-owner-group -b "$DEB_ROOT" "$DIR/dist/${PKG}_${VER}_${DEB_ARCH}.deb"

# ── 3. Fedora / RHEL / openSUSE (.rpm) ───────────────────────────────────────
if command -v rpmbuild >/dev/null 2>&1; then
    echo "==> 3. Building .rpm package..."
    RPM_TOP="$DIR/build/rpm"
    mkdir -p "$RPM_TOP/BUILD" "$RPM_TOP/BUILDROOT" "$RPM_TOP/RPMS" "$RPM_TOP/SOURCES" "$RPM_TOP/SPECS" "$RPM_TOP/SRPMS" "$RPM_TOP/rpmdb"
    cat <<EOF > "$RPM_TOP/SPECS/${PKG}.spec"
Name:           ${PKG}
Version:        ${VER}
Release:        ${REL}
Summary:        Native C/GTK4 EC fan control utility for Clevo and Acer laptops
License:        GPL-3.0-or-later
URL:            https://github.com/shrey457/Clevo-Fan-Control
Packager:       Shreyash <https://github.com/shrey457>
Requires:       gtk4, libcap, polkit

%description
Fast, lightweight Embedded Controller (EC) thermal dashboard and CLI with
live CPU/GPU arc gauges, 60-second trend chart, curve editor, and Zero-RPM
quiet mode. Works across GNOME, KDE Plasma, Cinnamon, XFCE, and Wayland.

%install
rm -rf %{buildroot}
mkdir -p %{buildroot}
cp -a ${STAGE}/* %{buildroot}/

%files
/usr/bin/fan-control
/usr/bin/fan-gui
/usr/share/applications/io.github.shrey457.ClevoFanControl.desktop
/usr/share/metainfo/io.github.shrey457.ClevoFanControl.metainfo.xml
/usr/share/icons/hicolor/scalable/apps/io.github.shrey457.ClevoFanControl.svg
/usr/share/icons/hicolor/scalable/apps/fan-control.svg
/usr/share/icons/hicolor/scalable/apps/fan-control-symbolic.svg

%post
$(cat "$DIR/packaging/postinst" | tail -n +2)

%preun
$(cat "$DIR/packaging/prerm" | tail -n +2)

%postun
$(cat "$DIR/packaging/postrm" | tail -n +2)
EOF
    rpmbuild -bb --nodeps \
        --define "_topdir $RPM_TOP" \
        --define "_tmppath /tmp" \
        --define "_dbpath $RPM_TOP/rpmdb" \
        --define "debug_package %{nil}" \
        "$RPM_TOP/SPECS/${PKG}.spec"
    cp -f "$RPM_TOP"/RPMS/*/*.rpm "$DIR/dist/${PKG}_${VER}_${RPM_ARCH}.rpm"
fi

# ── 4. Arch Linux / Manjaro (.pkg.tar.zst) ───────────────────────────────────
if command -v zstd >/dev/null 2>&1; then
    echo "==> 4. Building Arch package..."
    ARCH_ROOT="$DIR/build/arch"
    mkdir -p "$ARCH_ROOT"
    cp -a "$STAGE/." "$ARCH_ROOT/"
    INSTALLED_SIZE=$(du -sb "$ARCH_ROOT/usr" | awk '{print $1}')
    BUILD_DATE=$(date +%s)
    cat <<EOF > "$ARCH_ROOT/.PKGINFO"
pkgname = ${PKG}
pkgbase = ${PKG}
pkgver = ${VER}-${REL}
pkgdesc = Native C/GTK4 EC fan control utility for Clevo and Acer laptops
url = https://github.com/shrey457/Clevo-Fan-Control
builddate = ${BUILD_DATE}
packager = Shreyash <https://github.com/shrey457>
size = ${INSTALLED_SIZE}
arch = ${RPM_ARCH}
license = GPL3
depend = gtk4
depend = libcap
depend = polkit
EOF
    cp -f "$DIR/packaging/fan-control.install" "$ARCH_ROOT/.INSTALL"
    tar --zstd -cf "$DIR/dist/${PKG}-${VER}-${REL}-${RPM_ARCH}.pkg.tar.zst" -C "$ARCH_ROOT" .PKGINFO .INSTALL usr
    cp -f "$DIR/PKGBUILD" "$DIR/dist/PKGBUILD"
fi

# ── 5. Universal tarball (.tar.gz) ───────────────────────────────────────────
echo "==> 5. Building universal tarball..."
tar -czf "$DIR/dist/${PKG}_${VER}_${DEB_ARCH}.tar.gz" -C "$STAGE" usr

# Clean intermediate staging & root binaries
rm -rf "$DIR/build" "$DIR/fan-control" "$DIR/fan-gui"

echo ""
echo "==> Done! Packages in dist/:"
ls -lh "$DIR/dist/"
