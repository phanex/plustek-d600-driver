# Product Definition: Plustek MobileOffice D600 ESP32-S3 Driver & Firmware

## Overview
Standalone embedded driver and firmware solution running on the ESP32-S3 microcontroller to interface with the Plustek MobileOffice D600 duplex document/receipt scanner (Genesys Logic GL843 controller, USB VID 0x07B3 / PID 0x0C27) via ESP-IDF USB Host API. The system enables autonomous receipt and document scanning, hardware paper detection, motor stepping control, duplex CIS imaging (24-bit RGB, 600 DPI), and automatic paper ejection.

## Target Hardware & Environment
- **Scanner:** Plustek MobileOffice D600
- **ASIC:** Genesys Logic GL843 USB 2.0 High-Speed Scanner Controller
- **Host Controller:** ESP32-S3 (USB Host mode via ESP-IDF `usb_host` driver, PSRAM required)
- **Host Test Bench:** Windows / Linux Python reference test-bench (`pyusb`, `libusb_package`) for protocol validation, visual verification, and automated regression testing

## Key Objectives & Functional Capabilities
1. **USB Host Protocol Engine:**
   - Full GL843 indirect register addressing over Control Endpoint 0 (`bRequest` 4/12).
   - Interrupt polling on EP 0x83 for hardware button triggers (Single-click Simplex, Double-click Duplex).
   - Paper sensor polling via register `0x41` (`DOCSNR` detection).
2. **Paper Feed & Motor Dynamics:**
   - Automated paper grip / bite (~3 mm into rubber rollers upon insertion).
   - High-speed smooth feed during CIS exposure without USB control stalls or motor PWM jitter.
   - Dynamic document scanning with tail clearance detection + margin lines.
   - High-speed reverse feed ejection (`FASTFED | MTRREV`, register `0x02 = 0x1C`) spitting paper back out to the input tray.
   - Complete motor coil de-energizing (`REG 0x02 = 0x00`) when idle to eliminate holding torque and gear wear.
3. **CIS Sensor & Imaging Pipeline:**
   - Accurate CIS illumination, exposure timing (`EXPR`, `EXPG`, `EXPB`), and AFE gain configuration.
   - Dual-CIS support (Front and Back duplex sensors).
   - High-throughput Bulk IN transfers on EP 0x81 (29,760 bytes per scan block).
   - 24-bit RGB line unpacking (4 interleaved 7,440-byte chunks -> 2,480 px width @ 600 DPI).
4. **Embedded Processing & Output:**
   - Memory-efficient line buffering or streaming on ESP32-S3 utilizing external PSRAM.
   - Image encoding (JPEG compression) or raw transfer over Wi-Fi / local SD storage.

## Target Users & Use Cases
- Embedded POS terminal integrations, mobile receipt digitizers, automated document intake kiosks where a full PC is absent or unnecessary.
