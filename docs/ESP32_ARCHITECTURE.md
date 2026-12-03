# ESP32-S3 Integration & Server Pipeline Architecture

## 1. Hardware Wiring (Plustek MobileOffice D600 PCB `11-01-802D-C`)
- **PCB Photos:** `docs/hardware/pcb_top_ports.jpg` and `docs/hardware/pcb_bottom.jpg`
- **USB Host Connection (`CN3` Mini-USB, Full-Speed 12 Mbps):**
  - `D-` (pin 2) -> ESP32-S3 `GPIO 19` (short twisted pair, solder to CN3 pins or nearby ~22–33 Ω matching resistors)
  - `D+` (pin 3) -> ESP32-S3 `GPIO 20`
  - `GND` (pin 5) -> Common `GND` between D600 PCB, DC-DC converter, and ESP32-S3
  - *Note:* When ESP32-S3 is soldered directly to `D+/D-`, do not plug a PC into `CN3` simultaneously.
- **Power Supply (15V DC input -> Step-Down DC-DC -> 5V/3.3V):**
  - D600 uses external **15V DC (1.0–1.2A)** for the stepper motor (~2.7W idle, ~8.5W scanning).
  - Tap **15V** after fuse `F1` (positive leg of electrolytic capacitor `C61`) into a compact buck converter (**Mini360 / MP1584**, pre-adjusted to **5V** or **3.3V**, locked with glue/varnish, insulated in heat-shrink/Kapton tape).
  - Do **not** power ESP32-S3 from the onboard SOT-223 LDO (will overheat/brownout on Wi-Fi TX peaks).

## 2. Streaming Architecture (ESP32-S3 -> Oracle Server / Paperless-ngx)
- **Transport:** `HTTP/HTTPS POST` with `Transfer-Encoding: chunked` over Caddy (port `443` TLS termination) -> Docker HTTP receiver container -> atomic `mv` into Paperless-ngx `consume/` directory.
  - WebDAV/SFTP/SCP are avoided because of unknown stream size, partial-file pickup by Paperless-ngx, and SSH key constraints.
- **Pre-warmed TLS Connection:** Initiate TLS handshake when paper is inserted (`Reg 0x41` sensor trigger); close cleanly on timeout if Scan is not pressed.
- **Dual-Core PSRAM Ring Buffer (8 MB Octal PSRAM):**
  - **Core 0:** USB Host (`EP 0x81` bulk IN via explicit `0x82` block requests + `EP 0x83` `0x20` EOP) writes raw blocks into a 6–7 MB PSRAM ring buffer.
  - **Core 1:** Reads from ring buffer and streams chunks over HTTPS (`X-D600-Mode`, timestamp-based filename), returning final HTTP status (`200 OK`) for scanner LED feedback.
  - Because GL843 uses host-paced `0x82` block requests, stepper speed naturally throttles if Wi-Fi lags.
- **Decoding & Post-Processing on Server:**
  - Server runs `driver/d600_image.py` (supports all 7 modes, calibrated levels/gamma, auto-crop, and PDF assembly) with zero decoding load on ESP32-S3.
