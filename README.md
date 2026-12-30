<div align="center">
  <img src="assets/fan-control.svg" alt="Clevo Fan Control logo" width="128" />

  <h1>Clevo Fan Control</h1>

  <p>A lightweight desktop app and CLI for monitoring temps and controlling dual fans on Clevo and Acer laptops running Linux. Written in C and GTK4.</p>

  <p>
    <a href="https://github.com/shrey457/Clevo-Fan-Control/releases"><img src="https://img.shields.io/github/v/release/shrey457/Clevo-Fan-Control?style=flat" alt="Latest release" /></a>
    <a href="https://github.com/shrey457/Clevo-Fan-Control/releases"><img src="https://img.shields.io/github/downloads/shrey457/Clevo-Fan-Control/total?style=flat" alt="Total downloads" /></a>
    <a href="https://github.com/shrey457/Clevo-Fan-Control/stargazers"><img src="https://img.shields.io/github/stars/shrey457/Clevo-Fan-Control?style=flat" alt="GitHub stars" /></a>
    <a href="https://github.com/shrey457/Clevo-Fan-Control/commits"><img src="https://img.shields.io/github/last-commit/shrey457/Clevo-Fan-Control?style=flat" alt="Last commit" /></a>
    <a href="LICENSE"><img src="https://img.shields.io/github/license/shrey457/Clevo-Fan-Control?style=flat" alt="GPL-3.0 license" /></a>
  </p>

  <p>
    <img src="https://img.shields.io/badge/Linux-FCC624?style=flat&logo=linux&logoColor=black" alt="Linux" />
    <img src="https://img.shields.io/badge/C-A8B9CC?style=flat&logo=c&logoColor=black" alt="C" />
  </p>

  <p>
    <a href="#install">Install</a> &bull;
    <a href="#cli">CLI</a> &bull;
    <a href="#shortcuts">Shortcuts</a> &bull;
    <a href="#secure-boot">Secure Boot</a> &bull;
    <a href="https://github.com/shrey457/Clevo-Fan-Control/releases">Releases</a> &bull;
    <a href="https://github.com/shrey457/Clevo-Fan-Control/issues">Report a Bug</a>
  </p>
</div>

<p align="center">
  <img src="screenshot.png" alt="Clevo Fan Control dashboard showing CPU/GPU temperature gauges, fan speeds, operating modes, and a 60-second temperature graph" />
</p>

## Why I Made This

> **Note:** This repo is basically a subset of my [Acer Control Center](https://github.com/shrey457/Acer-Control-Center) app. Acer Control Center has everything in one place (fan control, fan curves, keyboard backlighting, and battery charge limits). Only install this repo if you just want standalone fan control, since both share `/usr/bin/fan-control` and shouldn't be installed at the same time.

If this helps you control the fan speed on your laptop, please drop a star on the repo so other Acer and Clevo Linux users can find it too.

> **Want keyboard RGB and battery charge limits as well?** I rolled this fan control helper together with keyboard backlighting and battery capping into [Acer Control Center](https://github.com/shrey457/Acer-Control-Center). Use this repo if you only want standalone fan control (they share `/usr/bin/fan-control`, so don't install both at the same time).

## What It Does

* **Four fan modes:** Auto (runs the custom curve), Max (100%), Quiet (0%), and Custom (manual sliders, linked or separate, plus a firmware reset button).
* **Live monitoring:** 4 arc gauges for CPU/GPU temps and fan RPM/duty, plus a 60-second temperature graph.
* **Custom fan curve:** Editable 6-point curve with Silent, Balanced, and Aggressive presets.
* **Status bar & script friendly:** `fan-control json` outputs readings cleanly for Waybar, Polybar, or shell scripts.

It follows your system light or dark theme on GNOME, KDE, Cinnamon, XFCE, and Wayland compositors.

## Hardware

I built and tested this on my **Acer Aspire 7 (A715-79G)** running Ubuntu 26.10. Other Clevo, Uniwill, TUXEDO, Sager, and XMG laptops that use the standard EC registers (`0x62`/`0x66`, duty `0xCE`/`0xCF`, RPM `0xD0`-`0xD3`) should work as well.

## Install

Download the package for your distro from the [Releases](https://github.com/shrey457/Clevo-Fan-Control/releases) page:

```bash
# Ubuntu / Debian / Mint
sudo apt install ./fan-control_2.0.0_amd64.deb

# Fedora / RHEL / openSUSE
sudo dnf install ./fan-control_2.0.0_x86_64.rpm

# Arch / Manjaro
sudo pacman -U ./fan-control-2.0.0-1-x86_64.pkg.tar.zst
```

On Ubuntu, double-clicking a local `.deb` triggers a warning about third-party packages. Installing with `sudo apt install` skips that warning.

### Build from source

Install `gcc`, `make`, `pkg-config`, GTK4 dev headers (`libgtk-4-dev` / `gtk4-devel` / `gtk4`), and `libcap` tools (`libcap2-bin` / `libcap`), then run:

```bash
make all
sudo ./install.sh
```

To build the `.deb`, `.rpm`, Arch, and tarball packages yourself:

```bash
./package.sh
```

## Secure Boot

When Secure Boot is enabled, Linux turns on kernel lockdown and blocks raw EC port access (`0x62`/`0x66`), even as root. If you see a Secure Boot banner in the app:

1. Reboot and tap `F2` (or `Del`) to open BIOS.
2. On Acer laptops, set a Supervisor Password under Security (the Secure Boot toggle stays hidden until one is set).
3. Disable Secure Boot.
4. Save (`F10`) and boot back into Linux.

## Shortcuts

| Key | Action |
| :--- | :--- |
| `1` / `2` / `3` / `4` | Auto / Max / Quiet / Custom mode |
| `R` | Reset fans to firmware auto |
| `Esc` / `Ctrl+Q` | Quit |

## CLI

```bash
fan-control dump       # CPU/GPU temps, duty %, and RPM
fan-control json       # JSON output for bars and scripts
fan-control set 60     # Set both fans to 60%
fan-control set1 45    # CPU fan only
fan-control set2 75    # GPU fan only
fan-control reset      # Hand control back to firmware auto
fan-control auto       # Run the curve loop in a terminal
```

## Uninstall

Uninstalling stops the app, hands fan control back to firmware auto, and removes all installed files.

```bash
sudo apt purge fan-control     # Debian / Ubuntu / Mint
sudo dnf remove fan-control    # Fedora / openSUSE
sudo pacman -R fan-control     # Arch
sudo ./uninstall.sh            # Source install
```

## How I Built It

* I gave `CAP_SYS_RAWIO` only to the `fan-control` CLI binary (`src/main.c`) for EC port access. The GUI (`fan-gui.c`) runs unprivileged and calls it via `fork()`/`execv()`.
* GPU temperature is read from the EC first and `hwmon` second. `nvidia-smi` only runs as a throttled fallback when the dedicated GPU isn't suspended.
* I defaulted GTK4 to Cairo rendering (`GSK_RENDERER=cairo`) so a tiny settings window doesn't load Vulkan or wake up the dedicated GPU. You can override it with that env var if you want.
* Auto mode uses a 3-sample moving average of `max(CPU, GPU)` with hysteresis ramp steps, and fails safe to 100% if the CPU sensor reading looks bogus.
* Compiled with `-O2 -Wall -Wextra -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wl,-z,relro,-z,now`.

## Support

If this worked on your machine, **please star this repo**! If you tested it on another Clevo, Acer, TUXEDO, Sager, XMG, or Uniwill model (or hit a bug), let me know in [Issues](https://github.com/shrey457/Clevo-Fan-Control/issues).

## License

[GPL-3.0](LICENSE)
