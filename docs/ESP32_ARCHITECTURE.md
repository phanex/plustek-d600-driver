# ESP32-S3 Integration & Server Pipeline Architecture

## 1. Hardware Wiring (Plustek MobileOffice D600 PCB `11-01-802D-C`)
- **PCB Photos:** `docs/hardware/pcb_top_ports.jpg` and `docs/hardware/pcb_bottom.jpg`
- **USB Host Connection (`CN3` Mini-USB, Full-Speed 12 Mbps):**
  - `D-` (pin 2) -> ESP32-S3 `GPIO 19` (short twisted pair, solder to CN3 pins or nearby ~22–33 Ω matching resistors)
  - `D+` (pin 3) -> ESP32-S3 `GPIO 20`
  - `VBUS` (pin 1) -> `5 V` sense required! Even with the external 15 V PSU, GL843 monitors `CN3` Pin 1 (`R95`/`R96`) per USB 2.0 spec before asserting its 1.5 kΩ `D+` pull-up.
    - *DevKit Note (YD-ESP32-S3):* The `USB-OTG` solder jumper on the back of the board must be bridged so 5 V reaches the native `USB` port's `VBUS` pin (never plug a PC/charger into `USB` while `COM` is connected).
  - `GND` (pin 5) -> Common `GND` between D600 PCB, DC-DC converter, and ESP32-S3.
- **Power Supply (15V DC input -> Step-Down DC-DC -> 5V/3.3V):**
  - D600 uses external **15V DC (1.0–1.2A)** for the stepper motor (~2.7W idle, ~8.5W scanning).
  - Tap **15V** after fuse `F1` (positive leg of electrolytic capacitor `C61`) into a compact buck converter (**Mini360 / MP1584**, pre-adjusted to **5V** or **3.3V**, locked with glue/varnish, insulated in heat-shrink/Kapton tape).
  - Do **not** power ESP32-S3 from the onboard SOT-223 LDO (will overheat/brownout on Wi-Fi TX peaks).

---

## 2. Verified USB 1.1 Full-Speed Protocol Findings (ESP32-S3 vs. PC High-Speed)
- **Full-Speed 64-Byte MPS Trimming (Critical):**
  - PC captures run at USB 2.0 High-Speed (`512`-byte Bulk MPS), where the vendor driver pads shading uploads (`14,848 + 512 = 15,360` B for 300 DPI; `30,208 + 512 = 30,720` B for 600 DPI) even though `SCAN_CMD (0x0082)` declares **`15,112` B (`0x3B08`)** and **`30,232` B (`0x7618`)**.
  - On ESP32-S3 USB 1.1 Full-Speed (`64`-byte MPS), GL843 halts its Bulk OUT DMA at exact `SCAN_CMD` byte count and **NAKs** trailing zero-padding packets.
  - `firmware/esp32/tools/export_sequences.py` trims trailing `0x00` padding to exact `SCAN_CMD` lengths (`264` B for 300 DPI, `24` B for 600 DPI).
- **Bulk Chunking:** ESP32-S3 DWC2 limits single transfers to 1023 packets; `gl843_driver.c` caps single bulk chunks at `16,384` B (`256 × 64` B) without injecting ZLPs on Bulk OUT.
- **Measured Live Throughput on ESP32-S3 (Octal 8 MB PSRAM, `16 MB` Dual-OTA):**
  - `Simplex 300 DPI Grayscale`: `8 ms/block` (`74` blocks / `734,080 B`, `EP 0x83 = 0x20` EOP, `579 ms` reverse eject).
  - `Simplex 300 DPI Color`: `25 ms/block` (`~1.19 MB/s` burst); `16` blocks (`476,160 B`) streamed over HTTPS in `1,724 ms` (`HTTP 200`).
  - `Duplex 300 DPI Color`: `16` blocks (`952,320 B`) streamed over HTTPS in `3,125 ms` (`HTTP 200`, verified front + rear PNGs).
  - `Simplex 600 DPI Color`: `246.6 KB/s` (`HTTP 200`); `Duplex 600 DPI Color`: `170.7 KB/s` (`HTTP 200`); `Duplex 600 DPI Gray`: `195.7 KB/s` (`HTTP 200`).

---

## 3. Streaming Architecture & Sidecar HTTP/HTTPS Contract (ESP32-S3 -> Server / Paperless-ngx)
- **Dual-Core PSRAM Ring Buffer:**
  - **Core 0:** USB Host (`EP 0x81` bulk IN via `0x82` block requests + async `EP 0x83` `0x20` EOP) writes raw blocks into a **4 MB PSRAM ring buffer** (`ring_stream.c`).
  - **Core 1:** `uploader.c` drains `16 KB` chunks over **`HTTP/HTTPS POST` (`Transfer-Encoding: chunked`)** concurrently while scanning. If Wi-Fi lags, the ring buffer back-pressures `0x82` block requests naturally.
- **NVS Persistent Configuration (`app_config.c`):**
  - Stores Wi-Fi SSID/pass, SoftAP fallback (`D600-Scanner` / `plustek600` at `192.168.4.1`), upload URL, custom Auth header + token, TLS mode (`Standard CA bundle` / `Skip Verify` / `Custom CA PEM + mTLS client cert & key`), default scan preset (`Side × DPI × Color` + `default_passthrough`), physical button multi-click rules (`btn_single` `1x`, `btn_double` `2x`, `btn_triple` `3x` with configurable `btn_window_ms` default `500 ms` -> `scan`/`eject`/`wifi_ap`/`none` with per-rule `passthrough`, plus `btn_dry_run`), and `auto_upload` / `auto_eject`.
  - **Paper Exit Modes:** `Return` (`passthrough=false`, reverse eject out front slot via `Reg 0x02 = 0x1C`, `max(3000, blocks * per_blk + 1300)` steps) vs `Passthrough` (`passthrough=true`, forward eject out back slot via `Reg 0x02 = 0x18`, `2500` steps).
- **HTTP/HTTPS `POST` Headers Sent by ESP32-S3 to Sidecar:**
  - `Content-Type: application/octet-stream`
  - `Transfer-Encoding: chunked`
  - `X-D600-Mode-Id`: `0..6` (raw binary layout ID for `driver/d600_image.py`)
  - `X-D600-Mode`: human-readable hardware mode name
  - `X-D600-Side`: `front` | `back` | `duplex`
  - `X-D600-Color`: `color` | `gray` | `bw`
  - `X-D600-DPI`: `300` | `600`
  - `X-D600-Duplex`: `0` | `1` (whether raw stream interleaves front+rear frames)
  - `X-D600-Pix-Len`, `X-D600-St-Len`: per-block pixel & status sizes
  - Optional configured auth header (e.g. `Authorization: Bearer <token>` or `X-API-Key: <key>`)
- **ESP32-S3 Web UI & REST API (Port `80`):**
  - `GET /` — Tabbed Web UI (`Scan`, `Sidecar & TLS`, `Wi-Fi & System`)
  - `GET /api/status` — Live scanner state (`DISCONNECTED`, `IDLE_EMPTY`, `BITING`, `PAPER_CLAMPED`, `SCANNING`, `UPLOADING`, `EJECTING`, `ERROR`), live phase description (`detail`, `cur_blocks`, `cur_bytes`), Wi-Fi, OTA slot, last scan stats
  - `GET / POST /api/config`, `POST /api/config/reset` — Read/update NVS config
  - `POST /api/test_connection` — Performs `GET` to configured `upload_url` with configured TLS & auth headers
  - `POST /api/scan` — `{ "side": "front"|"back"|"duplex", "dpi": 300|600, "color": "color"|"gray"|"bw", "eject": bool, "passthrough": bool, "upload": bool, "max_blocks": int }` (also accepts legacy `"mode": 0..6`)
  - `POST /api/bite`, `POST /api/eject` (`{"steps": N, "passthrough": bool}`), `POST /api/stop`, `GET /api/last_scan.bin`
  - `POST /api/ota` — Raw `.bin` upload into inactive `3 MB` OTA slot (`ota_0`/`ota_1`) with automatic rollback protection

---

## 4. Continuing Client / Sidecar Development on Windows
1. **Local Cross-Platform Test Receiver:** Run on Windows from repo root:
   ```bat
   python firmware\esp32\tools\mock_receiver.py --port 8080 --token "Bearer dev-key"
   ```
   (Add `--cert srv.pem --key srv.key` for HTTPS testing; automatically decodes raw `.bin` streams via `driver/d600_image.py` honoring `X-D600-Mode-Id`, `X-D600-Side`, and `X-D600-Color`.)
2. **Decoding & Post-Processing on Server/Sidecar:**
   - Use `driver/d600_image.py` (`--duplex`, `--600dpi`, `--gray`, `--bw`, `--crop`, calibrated levels/gamma) to produce PNG/PDF files and atomically move into Paperless-ngx `consume/`.
3. **Remote Firmware Updates (No USB Cable Needed):**
   - Upload any future `d600_esp32.bin` via the Web UI (**Wi-Fi & System → Firmware Update**) or `POST http://<esp-ip>/api/ota`.
6. **Cloud Firmware Builds (GitHub Actions — Zero Local ESP-IDF Install):**
   - `.github/workflows/build-esp32.yml` builds `firmware/esp32/` automatically via `espressif/esp-idf-ci-action@v1` (`v5.4.4`, target `esp32s3`) on every push to `firmware/esp32/**`, PR, manual dispatch, or `v*` tag.
   - Outputs in `d600-esp32s3-firmware` artifact (and GitHub Releases on `v*` tags):
     - `d600_esp32.bin`: OTA app binary for Web UI / `POST /api/ota`.
     - `d600_esp32_merged.bin`: single `0x0` combined flash image (`esptool.py --chip esp32s3 write_flash 0x0 d600_esp32_merged.bin`, no local ESP-IDF required).
