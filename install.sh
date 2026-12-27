#!/usr/bin/env bash
# Universal Installer for Fan Control (pure C + GTK4)
set -e

if [ "$(id -u)" -ne 0 ]; then
    echo "[*] Requesting administrator privileges to install..."
    exec sudo bash "$0" "$@"
fi

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$DIR"

PREFIX="${PREFIX:-/usr/local}"

echo "=========================================="
echo "  Installing Fan Control to $PREFIX"
echo "=========================================="

# Compile native C binaries
make all
strip fan-control fan-gui 2>/dev/null || true

# Clean legacy desktop/icon files from older Python versions
rm -f "$PREFIX/share/applications/fan-control.desktop" \
      /usr/share/applications/fan-control.desktop \
      "$PREFIX/share/icons/hicolor/"*"/apps/fan-control.png" \
      "$PREFIX/share/icons/hicolor/"*"/apps/fan-control-tray.png" \
      "$PREFIX/lib/libfan-ec.so" "$PREFIX/lib64/libfan-ec.so" 2>/dev/null || true

# Install binaries, desktop entry, MetaInfo, and SVG icons
make PREFIX="$PREFIX" install

# Grant raw EC I/O capability ONLY to the small fan-control CLI binary
if command -v setcap >/dev/null 2>&1; then
    setcap cap_sys_rawio+ep "$PREFIX/bin/fan-control"
    echo "[+] Granted cap_sys_rawio to $PREFIX/bin/fan-control"
else
    echo "[!] 'setcap' not found. Install libcap to run without sudo."
fi

# Refresh system icon & desktop caches
gtk-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" 2>/dev/null || true
update-desktop-database -q "$PREFIX/share/applications" 2>/dev/null || true

echo ""
echo "[+] Fan Control installed successfully!"
echo "    Launch GUI:  Search 'Fan Control' or run 'fan-gui'"
echo "    CLI readout: fan-control dump"
echo "    Uninstall:   sudo ./uninstall.sh"
