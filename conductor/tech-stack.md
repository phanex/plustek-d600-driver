# Technology Stack: Plustek MobileOffice D600 ESP32-S3 Firmware & Driver

## 1. Embedded Firmware
- **Microcontroller:** Espressif ESP32-S3 (Xtensa® dual-core 32-bit LX7 @ 240 MHz, with 8 MB Octal PSRAM)
- **Framework & SDK:** ESP-IDF v5.x
- **Core Languages:** C99 / C11
- **Operating System:** FreeRTOS (SMP)
- **USB Host Stack:** ESP-IDF USB Host Library (`esp_usb/usb_host.h`, asynchronous transfers, control & bulk client drivers)
- **Target Peripheral:** Plustek MobileOffice D600
  - Controller ASIC: Genesys Logic GL843 (USB VID `0x07B3`, PID `0x0C27`)
  - Optical Subsystem: Dual Contact Image Sensor (CIS), 24-bit RGB @ 600 DPI
  - Stepper Motor: Dual-coil stepper motor driven via GL843 internal PWM / step generator

## 2. Host Test Bench & Protocol Engineering
- **Runtime Environment:** Python 3.13 (Windows 11 / Linux)
- **USB Interface:** `pyusb` with `libusb-1.0` backend (`libusb_package`)
- **Image Processing & Decoding:** Pillow (`PIL.Image`), NumPy
- **Protocol Analysis Tools:** Wireshark (`USBPcap`), Custom Python parsers (`tools/parse_capture.py`)
- **Reverse Engineering Artifacts:** Hex-Rays / Binary Ninja disassemblies of SANE driver `libsane-pl84x.so`, extracted Windows WIA driver binaries

## 3. Communication & Data Formats
- **USB Endpoints:**
  - Control EP0: GL843 indirect register read/write (`bRequest` 4/12)
  - Bulk IN EP 0x81: Image scan streaming (29,760 bytes/block = 4 x 7,440-byte chunks + status)
  - Bulk OUT EP 0x02: Parameter tables & motor bite buffers (e.g., 512 bytes)
  - Interrupt IN EP 0x83: Hardware scan trigger button polling
- **Raster Output Formats:**
  - Raw uncompressed 24-bit RGB lines (2,480 px width @ 600 DPI)
  - Interlaced duplex lines (front + back sensors)
  - Target embedded compression: JPEG / PNG
