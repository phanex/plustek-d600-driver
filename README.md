# Plustek MobileOffice D600 — Standalone USB Driver & Protocol Spec

**Standalone, cross-platform driver and hardware protocol specification for the Plustek MobileOffice D600** (Genesys Logic **GL843**, USB VID `0x07B3`, PID `0x0C27`) — running on **Windows (`usbscan.sys`)** and **Linux (`libusb-1.0`, x86_64 & ARM/Raspberry Pi)** without Plustek DocuAction, WIA, or SANE.

> **Note:** This repository is published "as-is" to save other developers and hardware tinkerers weeks of USB reverse-engineering. Pull requests and forks are welcome, with no formal support guarantees.

---

## Supported Hardware Modes (Verified Live)

All 7 hardware modes below have been verified end-to-end on real D600 hardware with **dynamic end-of-page detection** (`EP 0x83 = 0x20`) and **proportional reverse eject**:

| Mode | Flags (`driver/d600_driver.py`) | Resolution | Block Size (`EP 0x81`) |
|---|---|---|---|
| **Simplex 300 DPI Color** | *(default)* | `1240 px` RGB | `29,760 B` (`29,696 + 64`) |
| **Duplex 300 DPI Color** | `--duplex` | `1240 px` RGB × 2 | `59,520 B` (`59,392 + 128`) |
| **Simplex 600 DPI Color** | `--600dpi` | `2480 px` RGB | `59,520 B` (`59,392 + 128`) |
| **Duplex 600 DPI Color** | `--600dpi --duplex` | `2480 px` RGB × 2 | `119,040 B` (`118,784 + 256`) |
| **Simplex 300 DPI Grayscale / BW** | `--gray` | `1240 px` 8-bit L | `9,920 B` (`9,728 + 192`) |
| **Duplex 300 DPI Grayscale / BW** | `--duplex --gray` | `1240 px` 8-bit L × 2 | `19,840 B` (`19,456 + 384`) |
| **Duplex 600 DPI Grayscale / BW** | `--600dpi --duplex --gray` | `2480 px` 8-bit L × 2 | `39,680 B` (`39,424 + 256`) |

---

## Quick Start

### 1. Install Dependencies
```bash
pip install -r requirements.txt
```
On **Linux** (x86_64 or Raspberry Pi / ARM), also ensure `libusb-1.0` is installed and add the `udev` rule so `sudo` is not required:
```bash
sudo apt install libusb-1.0-0
sudo cp 99-plustek-d600.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules && sudo udevadm trigger
```
On **Windows**, close `DocuAction` completely (including the system tray icon) before running the standalone driver.

### 2. Acquire a Raw Scan
```bash
# Simplex 300 DPI Color (default)
python driver/d600_driver.py

# Duplex 300 DPI Color
python driver/d600_driver.py --duplex

# Duplex 600 DPI Color (forward-only without reverse eject: add --no-eject)
python driver/d600_driver.py --600dpi --duplex
```
Insert a sheet into the front slot (rollers grip automatically), then press the physical **Scan** button on the scanner.

### 3. Decode & Post-Process to PNG
```bash
# Simplex 300 DPI Color with auto-crop & levels/gamma
python driver/d600_image.py driver/standalone_raw.bin scan.png --crop

# Duplex 300 DPI Color (outputs scan_front.png and scan_rear.png)
python driver/d600_image.py driver/standalone_duplex_raw.bin scan.png --duplex --crop

# Duplex 600 DPI Grayscale -> 1-bit B&W
python driver/d600_image.py driver/standalone_600_duplex_gray_raw.bin scan.png --600dpi --duplex --gray --crop --bw
```
Pass `--raw` to `driver/d600_image.py` to disable gamma/levels post-processing.

---

## ESP32-S3 Cloud Build & Flashing (No Local ESP-IDF Required)

Firmware for ESP32-S3 is built automatically in GitHub Actions (`.github/workflows/build-esp32.yml`, ESP-IDF `v5.4.4`):
- **First-time USB flash:** Download `d600-esp32s3-firmware` from Actions/Releases and flash `d600_esp32_merged.bin` at `0x0` using `esptool` (`pip install esptool && esptool.py --chip esp32s3 write_flash 0x0 d600_esp32_merged.bin`) or a browser-based ESP Web Flasher.
- **Subsequent updates (OTA):** Upload `d600_esp32.bin` directly in the scanner's Web UI (**Wi-Fi & System → Firmware Update** or `POST /api/ota`).

---

## Repository Structure

- `driver/` — Standalone cross-platform USB driver (`d600_driver.py`), image decoder/post-processor (`d600_image.py`), exact GL843 sequences (`exact_*_sequence.json`), motor intake curve (`motor_bite_real.bin`), and shading calibration payloads (`payloads*/`).
- `docs/HARDWARE_SSOT.md` — Canonical Single Source of Truth for the GL843 register map, USB endpoints, timing, duplex byte de-interleaving, and sensor behavior.
- `docs/ESP32_ARCHITECTURE.md` — ESP32-S3 hardware wiring, Wi-Fi/OTA Web UI, HTTP/HTTPS sidecar streaming contract, and Windows continuation guide.
- `firmware/esp32/` — Standalone ESP32-S3 USB Host appliance firmware (4 MB PSRAM ring buffer, dual-OTA, NVS config, Web UI, `1x/2x/3x` button triggers, Return/Passthrough eject, and the cross-platform `firmware/esp32/tools/mock_receiver.py`).
- `99-plustek-d600.rules` — Linux `udev` permissions rule for `07b3:0c27`.
