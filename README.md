<div align="center">

<img src="assets/fan-control.svg" width="128" height="128" alt="Fan Control Icon" />

# Clevo Fan Control for Linux

**A fast, lightweight desktop app and command-line tool to monitor temperatures and control dual fans on Clevo & Acer laptops.**

[![Linux](https://img.shields.io/badge/Linux-Wayland%20%26%20X11-brightgreen.svg?logo=linux&logoColor=white)](https://kernel.org)
[![Ubuntu / Debian / Mint](https://img.shields.io/badge/Ubuntu%20%2F%20Debian%20%2F%20Mint-24.04%2B-orange.svg?logo=ubuntu&logoColor=white)](dist/)
[![Fedora / RHEL / openSUSE](https://img.shields.io/badge/Fedora%20%2F%20RHEL%20%2F%20openSUSE-40%2B-blue.svg?logo=fedora&logoColor=white)](dist/)
[![Arch Linux](https://img.shields.io/badge/Arch%20Linux-pkg.tar.zst-1793d1.svg?logo=archlinux&logoColor=white)](dist/)
[![Native C + GTK4](https://img.shields.io/badge/App-Pure%20C%20%2B%20GTK4-4a86cf.svg)](fan-gui.c)
[![License: GPL-3.0](https://img.shields.io/badge/License-GPL--3.0-blue.svg)](LICENSE)

[Install](#-install) • [Features](#-highlights) • [Supported Laptops](#-will-it-work-on-my-laptop) • [Usage](#-controls--command-line) • [Secure Boot Note](#-why-does-it-say-secure-boot-active) • [Uninstall](#-uninstall) • [Under the Hood](#-under-the-hood)

</div>

---

## What It Does

Many laptops built on **Clevo** motherboards (like the **Acer Aspire 7**, **TUXEDO**, **Sager**, and **XMG** series) don't give you a built-in fan controller on Linux.

This app gives you direct, safe control over both your CPU and GPU fans—with a **tiny native C + GTK4 interface** that opens instantly, matches your desktop theme automatically, and uses almost zero memory.

---

## Preview

<p align="center">
  <img src="screenshot.png" alt="Clevo Fan Control running on Ubuntu with GNOME dock icon" width="820" />
</p>

---

## Highlights

- **Tiny & Instant**: Built in **pure C + GTK4**—zero Python, zero PyQt, zero Electron, zero heavy runtime.
- **Feels Native Everywhere**: Matches light and dark mode automatically on **GNOME (Ubuntu), KDE Plasma, Cinnamon (Linux Mint), XFCE, MATE, LXQt, Sway, and Hyprland** (Wayland & X11).
- **4 Simple Modes**:
  1. **Automatic** — Smart curve adjusts fans smoothly based on CPU & GPU temperature.
  2. **Maximum** — Full 100% cooling for gaming, rendering, or heavy builds.
  3. **Quiet** — Silent Zero-RPM mode (`0%`) for light browsing and reading.
  4. **Custom** — Unlocks manual CPU & GPU sliders (linked or independent), quick presets, and a **Firmware Reset** button.
- **Live Monitoring**: 4 vector arc gauges (CPU temp, GPU temp, CPU fan, GPU fan) plus a smooth 60-second temperature trend chart.
- **Interactive Curve Editor**: Edit 6 `(Temperature °C → Fan %)` points with **Silent**, **Balanced**, and **Aggressive** presets.
- **Scriptable CLI**: Output live JSON (`fan-control json`) for Waybar, Polybar, i3blocks, or custom scripts.
- **Clean Removal**: Uninstalling closes the app, restores your laptop's factory firmware fan control, and removes every file cleanly.

---

## Will It Work on My Laptop?

- **Acer Aspire 7** series (e.g., A715-79G Clevo base) — **✅ Tested & verified** *(built and tested daily on this laptop)*
- **Clevo / Uniwill / TUXEDO / Sager / XMG** laptops using standard EC registers (`0x62`/`0x66`, fan duty `0xCE`/`0xCF`, RPM `0xD0`–`0xD3`)

---

## Install

### Option 1: Ready-to-Install Package (Easiest)

| Your Linux Distro | Install Command |
|---|---|
| **Ubuntu / Debian / Pop!_OS / Linux Mint** | `sudo apt install ./dist/fan-control_2.0.0_amd64.deb` |
| **Fedora / RHEL / CentOS** | `sudo dnf install ./dist/fan-control_2.0.0_x86_64.rpm` |
| **openSUSE** | `sudo zypper install ./dist/fan-control_2.0.0_x86_64.rpm` |
| **Arch Linux / Manjaro / EndeavourOS** | `sudo pacman -U ./dist/fan-control-2.0.0-1-x86_64.pkg.tar.zst` |
| **Any Other Linux Distro** | `sudo ./install.sh` |

> **Note:** On Ubuntu, double-clicking a `.deb` shows a standard "Potentially unsafe" / "Unknown publisher" notice because it's a local file outside the Snap Store. Installing with `sudo apt install` above works cleanly.

### Option 2: Build From Source

```bash
# Ubuntu / Debian / Mint
sudo apt install build-essential pkg-config libgtk-4-dev libcap2-bin

# Fedora / RHEL
sudo dnf install gcc make pkgconf-pkg-config gtk4-devel libcap

# Arch Linux / Manjaro
sudo pacman -S gcc make pkgconf gtk4 libcap
```

```bash
make all          # Compile ./fan-control and ./fan-gui
sudo ./install.sh # Install + grant cap_sys_rawio permission
./package.sh      # Rebuild .deb, .rpm, .pkg.tar.zst, and .tar.gz into dist/
```

---

## Controls & Command Line

### In-App Shortcuts

| Key | Action |
|---|---|
| <kbd>1</kbd> | Automatic mode |
| <kbd>2</kbd> | Maximum (100%) |
| <kbd>3</kbd> | Quiet (0% Zero RPM) |
| <kbd>4</kbd> | Custom manual mode |
| <kbd>R</kbd> | Reset to factory EC firmware auto control |
| <kbd>Esc</kbd> or <kbd>Ctrl</kbd> + <kbd>Q</kbd> | Close window |

### Command Line (`fan-control`)

```bash
fan-control dump       # Print CPU/GPU temps, fan %, and RPM
fan-control json       # Output JSON (great for Waybar / Polybar / scripts)
fan-control set 60     # Set both fans to 60%
fan-control set1 45    # Set CPU fan to 45%
fan-control set2 75    # Set GPU fan to 75%
fan-control reset      # Restore laptop's built-in firmware auto control
fan-control auto       # Run standalone dynamic curve loop in terminal
```

---

## Why Does It Say "Secure Boot Active"?

When **UEFI Secure Boot** is turned on, Linux enables **Kernel Lockdown**, which blocks raw hardware port access (`ioperm` to EC ports `0x62`/`0x66`)—even for `root`.

**To unlock fan control (Acer / Clevo BIOS):**
1. Reboot and tap **F2** (or **Del**) repeatedly to enter BIOS.
2. Under **Security**, choose **Set Supervisor Password** *(Acer BIOS hides the Secure Boot toggle until a supervisor password is set)*.
3. Under **Boot** (or **Security**), set **Secure Boot** to **Disabled**.
4. Press **F10** to save and reboot into Linux.

Once Secure Boot is disabled, Fan Control connects automatically and shows **`Connected`**.

---

## Uninstall

Uninstalling closes the app, restores factory firmware automatic fan control, disables the optional systemd service (if created), and removes all installed files and icons:

```bash
# Ubuntu / Debian / Mint
sudo apt remove --purge fan-control

# Fedora / openSUSE
sudo dnf remove fan-control

# Arch Linux / Manjaro
sudo pacman -R fan-control

# If installed with install.sh
sudo ./uninstall.sh
```

---

## Under the Hood

- **Least-Privilege Split Architecture**: Only the small `fan-control` CLI binary (`src/main.c`) holds `CAP_SYS_RAWIO` for direct Embedded Controller port I/O (`0x62`/`0x66`). The GTK4 GUI (`fan-gui.c`) runs completely unprivileged and invokes `fan-control` via shell-free `fork()`/`execv()`.
- **Hardened Build**: Compiled with `-O2 -Wall -Wextra -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wl,-z,relro,-z,now`.
- **Smooth Thermal Control**: Uses a 3-sample moving average of `max(CPU, GPU)`, temperature plausibility checks (fails safe to 100% on bad CPU readings), hysteresis ramp steps, and `35 ms` slider debouncing.
- **Cross-DE Native UI**: Pure C + GTK4 with Cairo vector gauges/graphs, XDG Desktop Portal dark/light detection (`org.freedesktop.appearance` `color-scheme`) over D-Bus, reverse-DNS desktop ID (`io.github.shrey457.ClevoFanControl`), and validated AppStream MetaInfo XML.
- **Fallback Sensors**: When EC access is unavailable (e.g., Secure Boot Lockdown), temperatures still display from Linux `thermal_zone`/`hwmon` (`coretemp`, `k10temp`, `amdgpu`, `i915`, `xe`) and `/usr/bin/nvidia-smi`.

---

## License

Licensed under the **GNU General Public License v3.0** ([LICENSE](LICENSE)).
