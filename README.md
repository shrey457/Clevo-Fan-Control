# Clevo Fan Control

A desktop app and CLI for monitoring temperatures and controlling dual fans on Clevo and Acer laptops running Linux. Written in C and GTK4.

![Clevo Fan Control running on Ubuntu](screenshot.png)

## What it does

Many Clevo-based laptops don't ship a fan control utility on Linux. This talks to the Embedded Controller (EC) directly so you can read CPU/GPU temperatures, duty percentage, and RPM, and set fan speeds from a GUI or the terminal.

- Four modes: Auto (uses the curve), Max (100%), Quiet (0%), and Custom (manual sliders, linked or separate, plus a firmware reset button).
- 4 arc gauges and a 60-second temperature graph.
- Editable 6-point fan curve with Silent, Balanced, and Aggressive presets.
- `fan-control json` output for Waybar, Polybar, or shell scripts.

Follows your system light or dark theme on GNOME, KDE, Cinnamon, XFCE, and Wayland compositors.

## Hardware

Tested on an **Acer Aspire 7 (A715-79G)** running Ubuntu 26.10. Other Clevo, Uniwill, TUXEDO, Sager, and XMG laptops using the standard EC registers (`0x62`/`0x66`, duty `0xCE`/`0xCF`, RPM `0xD0`-`0xD3`) should also work.

## Install

Download a package from the [Releases](https://github.com/shrey457/Clevo-Fan-Control/releases) page:

```bash
# Ubuntu / Debian / Mint
sudo apt install ./fan-control_2.0.0_amd64.deb

# Fedora / RHEL / openSUSE
sudo dnf install ./fan-control_2.0.0_x86_64.rpm

# Arch / Manjaro
sudo pacman -U ./fan-control-2.0.0-1-x86_64.pkg.tar.zst
```

On Ubuntu, double-clicking a local `.deb` triggers a warning about third-party packages. Installing with `sudo apt install` avoids it.

### From source

Install `gcc`, `make`, `pkg-config`, GTK4 dev headers (`libgtk-4-dev` / `gtk4-devel` / `gtk4`), and `libcap` tools (`libcap2-bin` / `libcap`), then:

```bash
make all
sudo ./install.sh
```

To build the `.deb`, `.rpm`, Arch, and tarball packages:

```bash
./package.sh
```

## Secure Boot

When Secure Boot is on, Linux enables kernel lockdown and blocks raw EC port access (`0x62`/`0x66`), even as root. If the app shows a Secure Boot banner:

1. Reboot and tap `F2` (or `Del`) to open BIOS.
2. On Acer laptops, set a Supervisor Password under Security (Secure Boot stays hidden until one is set).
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

Uninstalling stops the app, restores firmware auto fan control, and removes all installed files.

```bash
sudo apt purge fan-control     # Debian / Ubuntu / Mint
sudo dnf remove fan-control    # Fedora / openSUSE
sudo pacman -R fan-control     # Arch
sudo ./uninstall.sh            # Source install
```

## Notes on how it works

- Only the `fan-control` CLI binary (`src/main.c`) gets `CAP_SYS_RAWIO` for EC port access. The GUI (`fan-gui.c`) runs unprivileged and invokes it with `fork()`/`execv()`.
- GPU temperature is read from the EC first and `hwmon` second. `nvidia-smi` is only used as a throttled fallback when the dedicated GPU isn't suspended.
- GTK4 renders with Cairo (`GSK_RENDERER=cairo`) by default so it doesn't load Vulkan or wake the dedicated GPU. You can override it with the env var.
- Auto mode uses a 3-sample moving average of `max(CPU, GPU)`, hysteresis ramp steps, and fails safe to 100% if the CPU sensor reading looks bogus.
- Compiled with `-O2 -Wall -Wextra -fstack-protector-strong -D_FORTIFY_SOURCE=2 -Wl,-z,relro,-z,now`.

## License

[GPL-3.0](LICENSE)
