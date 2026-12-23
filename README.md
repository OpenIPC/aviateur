# Aviateur

<p align="center">
  <a href="https://github.com/OpenIPC/aviateur">
    <img src="assets/logo.svg" width="120" alt="Aviateur logo">
  </a>
</p>

<p align="center">
  <strong>OpenIPC FPV ground station for Linux, Windows, and macOS.</strong>
</p>

<p align="center">
  <img src="https://img.shields.io/github/license/OpenIPC/aviateur" alt="License">
  <img src="https://img.shields.io/github/v/release/OpenIPC/aviateur" alt="Release Status">
  <img src="https://img.shields.io/badge/platform-Linux%20%7C%20Windows%20%7C%20macOS-blue" alt="Platform Support">
</p>

---

Aviateur is a high-performance, low-latency FPV ground station specifically designed for
the [OpenIPC](https://openipc.org/) ecosystem. It allows you to receive and display digital video streams from your
drone with minimal lag, supporting modern codecs and hardware acceleration.

![Interface](docs/interface.webp)

## Features

- **Ultra-Low Latency**: Optimized for real-time FPV flight.
- **Cross-Platform**: Native support for Linux, Windows, and macOS.
- **Flight Recording**: Capture your flights in MP4.
- **Snapshots**: Save high-quality JPEG screenshots during flight.
- **Hardware Acceleration**: Utilizes GPU for efficient video decoding and rendering.
- **Audio Support**: Real-time audio streaming from the drone.
- **Telemetry & Stats**: Monitor bitrate and link quality in real-time.

## Supported Wi-Fi Adapters

Aviateur uses [devourer](https://github.com/OpenIPC/devourer) as its userspace USB Wi-Fi driver (no kernel module required). Supported Realtek USB chipsets include:

| Chipset | Standard | Example Adapters |
| --- | --- | --- |
| **RTL8812AU / RTL8811AU** | 802.11ac | ASUS USB-AC56 (`0b05:17d2`), generic `0bda:8812` / `0bda:881a` |
| **RTL8814AU** | 802.11ac | COMFAST CF-938AC / CF-960AC (`0bda:8813`) |
| **RTL8821AU** | 802.11ac | TP-Link Archer T2U Plus (`2357:0120`), generic `0bda:8821` |
| **RTL8822BU / RTL8812BU** | 802.11ac | TP-Link Archer T3U (`2357:012d`) |
| **RTL8821CU / RTL8811CU** | 802.11ac | COMFAST CF-811AC (`0bda:c811`) |
| **RTL8822CU / RTL8812CU** | 802.11ac | LB-LINK WDN1300H (`0bda:c812`), generic `0bda:c82c` |
| **RTL8822EU / RTL8812EU** | 802.11ac | LB-LINK BL-M8812EU2 (`0bda:a81a`) |
| **RTL8733BU / RTL8731BU** | 802.11n | LB-LINK BL-M8733BU2-L (`0bda:b733`), generic `0bda:f72b` |
| **RTL8852BU / RTL8832BU** | 802.11ax (Wi-Fi 6) | TP-Link Archer TX20U Nano (`35bc:0108`) |
| **RTL8852CU / RTL8832CU** | 802.11ax (Wi-Fi 6E) | TP-Link Archer TX50UH (`35bc:0101`) |

> **Note**: Common OEM-branded VID/PIDs are included in `80-aviateur.rules` for Linux non-root access. See the [devourer hardware table](3rd/devourer/README.md#supported-hardware) for full chipset details and notes.

## Quick Start

### Windows

1. Download [Zadig](https://zadig.akeo.ie/).
2. Select your adapter in Zadig (*Options* → *List All Devices*).
3. Install the **libusb** driver.
4. Run `aviateur.exe`.
   > **Note**: If the application fails to start, install the [Microsoft Visual C++ Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist).

### Linux (Ubuntu 24.04 / Debian 13 or higher)

1. Set up udev rules (required for non-root access):
    - Copy the provided `80-aviateur.rules` to `/etc/udev/rules.d/` (it covers common supported Realtek/MediaTek adapters; you can also add your own vendor & product IDs if needed):
      ```bash
      sudo cp 80-aviateur.rules /etc/udev/rules.d/
      ```
    - Reload udev rules and apply them immediately (or replug your adapter, no reboot needed):
      ```bash
      sudo udevadm control --reload-rules && sudo udevadm trigger --subsystem-match=usb
      ```
2. Launch AppImage.
   > **Note**: If rules are not set, you must run the application with `root` privileges.

### macOS (Apple Silicon, macOS 15.0 or higher)

1. Mount DMG and move `aviateur.app` to `Applications`.
2. Remove the macOS quarantine attribute (required because the app is not notarized):
   ```bash
   xattr -cr /Applications/aviateur.app
   ```
3. Launch app.

## How to Build

### Prerequisites

- CMake 3.18+
- C++20 compatible compiler

#### Windows (using vcpkg)

1. Install [vcpkg](https://github.com/microsoft/vcpkg).
2. Install dependencies:
   ```powershell
   .\vcpkg install libusb ffmpeg libsodium
   ```
3. Set `VCPKG_ROOT` environment variable to your vcpkg path.
4. Build:
   ```bash
   git clone https://github.com/OpenIPC/aviateur
   git submodule update --init --recursive -- 3rd/json 3rd/mINI 3rd/vecgui
   git submodule update --init -- 3rd/devourer
   mkdir build && cd build
   cmake ..
   cmake --build .
   ```

#### Linux (Ubuntu/Debian)

```bash
sudo apt install cmake libavformat-dev libavcodec-dev libswresample-dev \
                 libswscale-dev libavutil-dev libvulkan-dev libusb-1.0-0-dev \
                 libsodium-dev xorg-dev libpcap-dev
git clone https://github.com/OpenIPC/aviateur
git submodule update --init --recursive -- 3rd/json 3rd/mINI 3rd/vecgui
git submodule update --init -- 3rd/devourer
mkdir build && cd build
cmake ..
make
```

#### macOS (Homebrew)

```bash
brew install pkgconf libusb ffmpeg libsodium libpcap cmake
git clone https://github.com/OpenIPC/aviateur
git submodule update --init --recursive -- 3rd/json 3rd/mINI 3rd/vecgui
git submodule update --init -- 3rd/devourer
mkdir build && cd build
cmake ..
make
```

## Troubleshooting

- **Windows Build**: If CMake fails to find packages despite `VCPKG_ROOT` being set, the pre-installed vcpkg from Visual
  Studio might be overriding it. In `CMakeLists.txt`, you may need to explicitly set `CMAKE_TOOLCHAIN_FILE` to your
  vcpkg path.
- **WSL2**: If you are trying to run Aviateur inside WSL2, you will need to map the USB adapter using `usbipd`.
  See [wsl-map-usb.md](wsl-map-usb.md) for details.

## Roadmap

- [x] Zero-Copy YUV renderer (only on macOS).
- [ ] Integrated Ground-side OSD.
- [ ] Full MAVLink telemetry support.
- [x] Support for additional Wi-Fi chipsets.

## License

Aviateur is released under the [GPL-3.0 License](LICENSE).

---
<p align="center">Part of the <a href="https://github.com/OpenIPC">OpenIPC Project</a></p>
