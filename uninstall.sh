#!/usr/bin/env bash
# Clean Uninstaller for Fan Control
set -e

if [ "$(id -u)" -ne 0 ]; then
    echo "[*] Requesting administrator privileges to uninstall..."
    exec sudo bash "$0" "$@"
fi

PREFIX="${PREFIX:-/usr/local}"

echo "=========================================="
echo "  Uninstalling Fan Control"
echo "=========================================="

# Close running GUI if open
pkill -x fan-gui >/dev/null 2>&1 || true

# Restore fans to EC firmware automatic control before removing binary
for bin in /usr/bin/fan-control /usr/local/bin/fan-control "$PREFIX/bin/fan-control"; do
    if [ -x "$bin" ]; then
        "$bin" reset >/dev/null 2>&1 || true
        break
    fi
done

# Disable optional systemd service if user created one
if command -v systemctl >/dev/null 2>&1 && [ -f /etc/systemd/system/fan-control.service ]; then
    systemctl disable --now fan-control.service >/dev/null 2>&1 || true
    rm -f /etc/systemd/system/fan-control.service
    systemctl daemon-reload >/dev/null 2>&1 || true
fi

# Remove current and legacy files
for base in "$PREFIX" "/usr" "/usr/local"; do
    [ -d "$base" ] || continue
    rm -f "$base/bin/fan-control" "$base/bin/fan-gui"
    rm -f "$base/lib/libfan-ec.so" "$base/lib64/libfan-ec.so"
    rm -f "$base/share/applications/fan-control.desktop" \
          "$base/share/applications/io.github.shrey457.ClevoFanControl.desktop"
    rm -f "$base/share/metainfo/io.github.shrey457.ClevoFanControl.metainfo.xml"
    rm -f "$base/share/icons/hicolor/scalable/apps/fan-control.svg" \
          "$base/share/icons/hicolor/scalable/apps/io.github.shrey457.ClevoFanControl.svg" \
          "$base/share/icons/hicolor/scalable/apps/fan-control-symbolic.svg"
    rm -f "$base/share/icons/hicolor/"*"/apps/fan-control.png" \
          "$base/share/icons/hicolor/"*"/apps/fan-control-tray.png"
done

gtk-update-icon-cache -q -t -f /usr/share/icons/hicolor 2>/dev/null || true
gtk-update-icon-cache -q -t -f "$PREFIX/share/icons/hicolor" 2>/dev/null || true
update-desktop-database -q /usr/share/applications 2>/dev/null || true
update-desktop-database -q "$PREFIX/share/applications" 2>/dev/null || true
if command -v ldconfig >/dev/null 2>&1; then
    ldconfig 2>/dev/null || true
fi

echo "[+] Fan Control cleanly uninstalled and fans restored to firmware auto."
