# EOP and Correctness Audit — Handoff Protocol (2026-12-17)

**Repository:** `phanex/plustek-d600-driver`
**Device:** Plustek MobileOffice D600, Genesys Logic GL843, USB VID `0x07B3`, PID `0x0C27`
**Audited HEAD:** `b3f0dc67c9bf042a8ab93f158cab85dc60ba32ee`
**Audience:** the maintainer's local agent (Antigravity + Hydrogen) working on site with the physical scanner, and the maintainer.
**Method:** static, read-only audit of the repository and its commit history. No code was run, built, imported, or tested for this document. Every statement that needs the physical device is marked as such.
**Canonical protocol source:** `docs/HARDWARE_SSOT.md` (SSOT). This document does not override the SSOT; where it proposes SSOT wording, the proposal is marked and must be verified live before it becomes SSOT text.

## How to read this document

Labels used throughout:

- **[FACT]** — directly in code, documentation, or commit history; cited `file:line` or commit.
- **[LIKELY]** — strong inference from code + documented platform semantics.
- **[HYPOTHESIS]** — plausible, needs hardware discrimination.
- **[PROPOSAL]** — suggested experiment, design, or value. A proposal is **not** a hardware constant.

Repository rules that bind all work derived from this document (from `AGENTS.md`):

1. Focus on **one active step** at a time (Conductor discipline). This document is a backlog and experiment plan, not permission to do everything at once.
2. `docs/HARDWARE_SSOT.md` is the canonical Single Source of Truth.
3. **Zero invented constants.** Every register address, bitmask, and timing in code must trace to the SSOT. Anything in this document marked [PROPOSAL] must be measured live before it enters code or SSOT.
4. Hardware claims are `[VERIFIED LIVE]` only after a maintainer-observed run on the physical D600.
5. All documentation, plans, logs, and artifacts in **English**.
6. Firmware is built in **GitHub Actions only** (`.github/workflows/build-esp32.yml`, ESP-IDF v5.4.4, target `esp32s3`). No local ESP-IDF toolchain is required or expected.
7. Success is defined by physical scan execution with the standalone driver/firmware, without vendor software.

## Threat model (owner decision, recorded once)

The scanner lives at home on a trusted LAN. The owner has explicitly deprioritized security hardening for this project and accepted that risk. This audit therefore ranks **correctness, scan integrity, EOP behaviour, USB lifecycle, and reliability first**. Known security findings are recorded briefly in Appendix A as accepted-risk notes with one standing instruction: **do not expose the ESP32 web UI, OTA endpoint, or sidecar to the internet** (no port forwarding, no public reverse proxy) without revisiting Appendix A. Nothing else in this document depends on security work.

## Executive summary

The protocol work is strong: SSOT with provenance badges, exact GL843 sequences, seven hardware modes verified live on PC, honest Conductor tracks that do not hide unfinished work. The weak perimeter is engineering correctness around the protocol:

1. **EOP on ESP32.** The paper sensor was not disabled by one switch. Mid-scan `READ_EXT(0x21)` debug reads were removed because bank switching corrupts the image; `EP 0x83` EOP was demoted to a fallback because it fired prematurely at Full-Speed; optical CIS EOP replaced it and was calibrated over five commits. The leading explanation is semantic, not electrical: `EP 0x83` byte `0x20` means "ADF sensor **state changed**" (SSOT), the firmware repeatedly stops/starts the interrupt watch with halt/flush/clear around bite/pre-stream/scan, events are queued without timestamps or phase, and the first `0x20` was historically trusted with no level or optical confirmation. Section 3 gives the definitive experiment matrix; the two fastest discriminators are a continuous-watch diagnostic build and a PC Full-Speed test through a USB 1.1 hub.
2. **A protocol fact is probably mislabelled.** In every mode, block size is exactly 8 full image lines and `pix_len` is the block size rounded down to a 512-byte multiple. The so-called "status trailer" (`st_len` bytes) is **[LIKELY]** the tail of line 8's pixels, not status. The decoder rendering it as pixels is probably correct; the SSOT wording and driver naming are probably wrong. This must be settled live or from archived raw data before anyone "fixes" the decoder (Section 2.4).
3. **Scan integrity.** Short reads are zero-padded or appended partial, abort/`max_blocks` are reported as success, exit codes are always 0 on the PC driver, a dead interrupt watch silently degrades to fixed-blocks scanning, and stale output files survive failed scans. Automation consuming this pipeline can silently ingest truncated, sheared, or stale scans. These are cheap, hardware-free fixes (Section 6, P0).
4. **USB lifecycle.** Stack-context use-after-return after transfer timeout, no USB mutex, DEV_GONE closing the device under in-flight transfers, interrupt resubmit/stop races with stale queue events. These bite exactly when the scanner misbehaves (Section 6, P0/P1).
5. **Uploader and job lifecycle.** `s_uploading` leaks, first-read timeout covers pre-stream calibration, `wait_done` timeout leaves a zombie uploader that corrupts the next scan; sidecar jobs are lost on restart, collide on same-millisecond IDs, and fail silently.
6. **No Python CI.** Nine happy-path tests exist and never run in CI; sequence JSONs — the heart of the protocol — have no validator.

Nothing in this document requires new hardware constants. The highest-value offline work is: honest scan-result semantics, preflight sequence validation, interrupt-watch error handling, meta/mode single-source-of-truth, and pattern-based decoder tests. The highest-value on-site work is the EOP experiment matrix in Section 3.4.

---

## 1. System overview (facts)

**[FACT]** Components:

- `driver/d600_driver.py` — standalone PC driver, Windows (`usbscan.sys`) and Linux (`libusb-1.0`), exact-sequence replay from `driver/exact_*_sequence.json` plus shading payloads in `driver/payloads*/`.
- `driver/d600_image.py` — raw block decoder/post-processor (front/rear de-interleave, mirror, levels/gamma, BW threshold, auto-crop).
- `firmware/esp32/` — ESP32-S3 USB Host appliance: GL843 driver, 4 MB PSRAM ring buffer, chunked HTTP(S) uploader, NVS config, web UI/REST API, OTA, LED/BOOT-button gestures, return/passthrough eject.
- `sidecar/` — FastAPI receiver: raw+meta ingest, decode, enhancement pipeline, PDF packing into a Paperless-ngx consume directory, raw retention/purge, reprocess CLI.
- `docs/HARDWARE_SSOT.md` — canonical protocol SSOT. `conductor/tracks/` — Conductor plans/specs, including the EOP tracks cited below.

**[FACT]** Seven hardware modes verified live on PC (README mode table; SSOT §8): simplex/duplex × 300/600 dpi × color/gray, minus simplex-600-gray (not a hardware mode; firmware maps front-600-gray requests to a duplex stream and relies on receiver side selection, `firmware/esp32/main/app_config.c:71-86`). BW is receiver post-processing of gray, not a hardware mode.

**[FACT]** ESP32 differences that matter: USB Full-Speed (12 Mbps, 64-byte bulk MPS) vs PC High-Speed (512-byte MPS); shading uploads trimmed to exact `SCAN_CMD` lengths because GL843 NAKs trailing padding at Full-Speed (`docs/ESP32_ARCHITECTURE.md:19-28`); bulk chunk cap 16,384 B in firmware.

---

## 2. Established facts

### 2.1 EOP history — exactly what changed, commit by commit

| Commit | Date | EOP/watch change |
|---|---|---|
| [`ace06c6`](https://github.com/phanex/plustek-d600-driver/commit/ace06c6) | 2026-12-04 | **[FACT]** Initial ESP32-S3 firmware. Interrupt callback, 8-entry byte queue, start/stop halt-flush-clear, descriptor-sized `num_bytes`, idle/scan watch lifecycle all already present. EP `0x20` was primary EOP at block ≥10, then profile trailing blocks. |
| [`b5282a1`](https://github.com/phanex/plustek-d600-driver/commit/b5282a1) | 2026-12-11 | **[FACT]** Added mid-scan debug at EP trigger: `write_indirect(0x41)` + `READ_EXT(0x32)` + `read_indirect()` (R41) plus `READ_EXT(0x21)` (B21), logging both before trailing countdown. Watch mechanism unchanged. |
| [`2f7b85a`](https://github.com/phanex/plustek-d600-driver/commit/2f7b85a) | 2026-12-11 | **[FACT]** Removed the mid-scan R41/B21 debug reads: bank switching caused diagonal static noise (`conductor/tracks/d600_eop_eject_calibration_20261211/spec.md:5-12`), consistent with the SSOT ban on `write_indirect(0x41)` during streaming (`docs/HARDWARE_SSOT.md:169`). EP remained primary EOP. Side effect: the only level check at event time disappeared. |
| [`0688381`](https://github.com/phanex/plustek-d600-driver/commit/0688381) | 2026-12-12 | **[FACT]** Demoted EP to fallback (`!seen_paper && (irq & 0x20) && block_idx >= 15`), added `seen_paper` (whole-block mean ≥10.0) and optical dark detection, latched `MOTOR_BUSY` handling for eject. |
| [`ef0996b`](https://github.com/phanex/plustek-d600-driver/commit/ef0996b), [`d70a851`](https://github.com/phanex/plustek-d600-driver/commit/d70a851) | 2026-12-12 | **[FACT]** Optical margin tightened; `dark_stop_blocks` configurable, default 1 @300 dpi / 2 @600 dpi (from 6/12). |
| [`38ef90d`](https://github.com/phanex/plustek-d600-driver/commit/38ef90d) | 2026-12-12 | **[FACT]** Eject `min_ms` floor enforced: `MOTOR_BUSY` clears in 48 ms on ESP32 vs ~1.65 s on Windows (`conductor/tracks/d600_reverse_eject_sensors_debug_20261212/spec.md:17-19`). |
| [`1ca3df5`](https://github.com/phanex/plustek-d600-driver/commit/1ca3df5) | 2026-12-12 | **[FACT]** Optical detection moved to tail line 7 of each block. |
| [`b3f0dc6`](https://github.com/phanex/plustek-d600-driver/commit/b3f0dc6) | 2026-12-12 | **[FACT]** HEAD. Production passthrough mode, optical rule `tail_mean < 4.0 && pct_gt20 < 1%` (`firmware/esp32/main/gl843_driver.c:919-944`), `max_blocks=3200` web default, reverse-eject debug track deferred. |

**[FACT]** Live failure pattern that forced the demotion: on Windows, EP fires once at blocks 266/282 for a 20 cm receipt; on ESP32 Full-Speed it fired prematurely at blocks 104–112 (300 color), 170 (300 gray), 493/1145 (600 duplex color). Bank `0x21` bit `0x20` also produced 16 ms pulses `0x00 -> 0x20 -> 0x00` in idle, with paper clamped and with slot empty (`conductor/tracks/d600_reverse_eject_sensors_debug_20261212/spec.md:13-16`).

**[FACT]** The interrupt mechanism itself (one reused transfer, callback queues byte 0, resubmit, 8-entry queue) has not changed since `ace06c6`. Premature events were not introduced by a commit; they are a property of the initial implementation in the ESP32/Full-Speed environment. Commits since then worked around consequences.

**[FACT]** Current firmware EOP condition: EP fallback only when `!seen_paper && (irq & 0x20) && block_idx >= 15` (`gl843_driver.c:872-876`); `seen_paper` set at whole-block mean ≥10.0 (`gl843_driver.c:933-937`). Once paper is seen optically, EP events are logged but cannot truncate. A genuinely black page that never sets `seen_paper` still depends on EP or `max_blocks`.

### 2.2 Sensor semantics as documented and as coded

**[FACT]** SSOT definitions:

- `EP 0x83` interrupt IN: byte `0x04` = button pressed; byte `0x20` (`AdfSensorMask = 32`) = "ADF paper feed sensor **state changed**" (`docs/HARDWARE_SSOT.md:42,117-121`).
- `READ_EXT(bank=0x21)` (`bRequest=12`, `wValue=0x008E`, `wIndex=0x21`, length 1): bit `0x04` button pressed (active high); bit `0x20` paper present when set, trailing edge cleared when clear (`docs/HARDWARE_SSOT.md:123-134`).
- Caveat: bank `0x21` bit `0x20` can remain latched at `0x20` after USB replug or aborted runs with empty rollers; use `Reg 0x41` bit 3 for intake arming (`docs/HARDWARE_SSOT.md:131-134`).
- `Reg 0x41` bit 3 (`0x08`) active-low intake: 0 = paper present, 1 = slot empty; settling delay 718 ms (`docs/HARDWARE_SSOT.md:136-138`). Bit 0 (`0x01`) `MOTOR_BUSY`; bit 6 (`0x40`) FIFO status in pre-feed/scan-start sync (`docs/HARDWARE_SSOT.md:166`; `firmware/esp32/main/gl843_regmap.h:28-42`).
- Never `write_indirect(0x41)` during active streaming — corrupts GL843 buffer state (`docs/HARDWARE_SSOT.md:169-170`).
- Cold-boot sensor arming write `6b326c126d406eff6fc0a608` powers the optical paper-sensor LED after USB power-on; R41 transitions `0x40 -> 0x48/0xEC` (`docs/HARDWARE_SSOT.md:171`). **[FACT]** Present in both implementations: PC `driver/d600_driver.py:597-603`; firmware identical register pairs `0x6B=0x32, 0x6C=0x12, 0x6D=0x40, 0x6E=0xFF, 0x6F=0xC0, 0xA6=0x08` + 20 ms (`gl843_driver.c:521-530`). Firmware arms once after connection, not before each bite/scan (`firmware/esp32/main/main.c:720-738`).
- Lamp registers: `Reg 0x6C` bit 7 primary CIS illumination; `Reg 0xA6` bit 1 auxiliary CIS channel (`docs/HARDWARE_SSOT.md:143-146`). Note the arming values `0x6C=0x12`, `0xA6=0x08` have both lamp bits **clear** — sensor-LED power must depend on other bits/registers in the arming block. Which one is **[UNKNOWN]** in repo evidence.

**[LIKELY]** `EP 0x20` does not encode direction. "Paper arrived" and "paper left" are the same byte; host context infers trailing edge. Any bounce, re-report of latched state, or sensor-power transition can produce the identical byte. Possible values from evidence: `0x04` button, `0x20` ADF change, **[LIKELY]** `0x24` both (all code tests bits, not equality: `gl843_driver.c:873`, `d600_driver.py:866`, `main.c:754-758`). `0x00`/other bits: no repo evidence; log raw if seen. The `BUTTONID = 12,40,4,8,32,64,96` table (`docs/VERIFICATION_REPORT.md:50-58`) belongs to the SANE/`READ_EXT(0x21)` context and must not be conflated with EP byte values.

**[FACT]** SSOT endpoint-size contradiction: endpoint table says EP `0x83` MaxPacketSize 8 bytes, 16 ms poll (`docs/HARDWARE_SSOT.md:42`); Windows pipe mapping says Pipe[2]/EP `0x83` MaxPacket 1 byte (`:178-180`). Windows driver requests 8 bytes via `IOCTL_WAIT_ON_DEVICE_EVENT` (`d600_driver.py:178-218`); Linux requests 1 byte (`d600_driver.py:468-535`); firmware requests descriptor MPS (`gl843_driver.c:52,128-163,695`), logged at enumeration but not preserved in scan logs. The actual Full-Speed descriptor values are not recorded anywhere in the repo.

**[FACT]** Watch lifecycle in firmware is stop/start, not continuous: started after connect/arming, drained in idle (only button acted on, `main.c:740-759`), stopped before bite and restarted after (`main.c:775-793`), stopped around button gestures (`main.c:491,524`) and remote commands (`main.c:829-858`); pre-stream replays with watch stopped, block loop starts watch immediately before block 1 and stops it after (`main.c:348-355`; `gl843_driver.c:860-862,973`). Start with a transfer already in flight does **not** reset the queue (`gl843_driver.c:678-703`); stop is halt→flush→clear with ≤250 ms wait, returning regardless (`gl843_driver.c:705-717`). Callback queues only byte 0 — no timestamp, status, actual length, or extra bytes — with zero-timeout queue send, so events drop silently when the 8-entry queue fills (`gl843_driver.c:44,78-92,217`).

**[LIKELY]** Consequence: an EP event is attributed to the block at which firmware drains it, not the phase/time at which it occurred. Events generated during bite/pre-stream are either discarded by queue reset/halt/flush/clear or — the dangerous case — re-reported after streaming begins and read as trailing edge.

**[FACT]** PC contrast: watch started once at block-scan start (after arming/bite/button/pre-stream), polled once per block before the next `0x82` command; first `0x20` at block ≥10 starts trailing countdown and watch is not re-armed; other bytes or early `0x20` stop+restart the watch (`d600_driver.py:850-875,987-1003`). No optical guard, no level confirmation — first qualifying `0x20` is trusted, and it works on PC. PC/ESP32 differences are therefore confounded: speed, host stack, watch lifecycle, request size, and block cadence all differ at once.

### 2.3 Per-mode geometry (computed from code constants)

**[FACT]** Profiles in `firmware/esp32/main/gl843_sequences.c:10446-10530`; detector geometry `gl843_driver.c:858,920-921,933,939`. Code defines `line_bytes = (pix_len + st_len) / 8`, tail slice = line index 6, `tail_off = 6*line_bytes`. This implies 8 lines (or duplex line-pairs) per block and width 1240 px @300 dpi / 2480 px @600 dpi in every mode — internally consistent. Width is not an explicit constant anywhere in firmware; geometry is implicit and duplicated in the receiver. That duplication is itself a finding (Section 6).

| Mode | pix_len | st_len | block B | line_bytes | width px | tail_off | tail_end | trailing | dark_stop |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Simplex 300 Color | 29,696 | 64 | 29,760 | 3,720 | 1,240 | 22,320 | 26,040 | 26 | 1 |
| Duplex 300 Color | 59,392 | 128 | 59,520 | 7,440 | 1,240×2 | 44,640 | 52,080 | 40 | 1 |
| Simplex 600 Color | 59,392 | 128 | 59,520 | 7,440 | 2,480 | 44,640 | 52,080 | 52 | 2 |
| Simplex 300 Gray | 9,728 | 192 | 9,920 | 1,240 | 1,240 | 7,440 | 8,680 | 26 | 1 |
| Duplex 300 Gray | 19,456 | 384 | 19,840 | 2,480 | 1,240×2 | 14,880 | 17,360 | 40 | 1 |
| Duplex 600 Color | 118,784 | 256 | 119,040 | 14,880 | 2,480×2 | 89,280 | 104,160 | 80 | 2 |
| Duplex 600 Gray | 39,424 | 256 | 39,680 | 4,960 | 2,480×2 | 29,760 | 34,720 | 80 | 2 |

**[FACT]** Tail slice is non-degenerate in all current profiles (`tail_end ≤ pix_len` with wide margin). The false-dark degenerate case (`tail_sum = 0` satisfying the dark test when the guard at `gl843_driver.c:924` skips sampling) requires a hypothetical future profile with `7*st_len > pix_len`. Add a static assert per profile anyway (Section 6).

**[FACT]** Trailing table is physically coherent: 26 blk @300 = 208 lines = 0.693″; 52 @600 = 416 lines = same distance. Duplex 40 @300 = 320 lines; 80 @600 = 640 lines = 1.067″. Duplex−simplex delta 14 blk @300 = 112 lines ≈ 0.373″, **[LIKELY]** the front/rear CIS separation along the feed path. The simplex-600 value 52 appears only in code (`gl843_sequences.c` profiles; `d600_driver.py:676`), not in SSOT/README — docs drift (Appendix B).

**[FACT]** Derived capacities: button cap 400 blocks = 3,200 lines (10.67″ @300, 5.33″ @600); web cap 3,200 blocks = 25,600 lines (85.3″/42.7″ — effectively "until EOP or jam"). Snapshot buffer 2560 KB holds 88 simplex-300-color blocks but only 22 duplex-600-color blocks; ring 4 MB holds ~141 / ~35 respectively.

### 2.4 The "status trailer" is probably pixel data — settle before touching the decoder

**[FACT arithmetic]** In all 7 modes, `pix_len` is exactly block size rounded down to a multiple of 512 and `st_len` is the remainder; block size is exactly 8 full lines at decoder width. **[LIKELY]** The split is a host read-chunking artifact (vendor reads N×512 packets + short final read) and the "status" bytes are the tail of line 8's pixels. The SSOT §8 reading (29,696 B pixels + 64 B status, 8 lines × 3,720 B) is internally inconsistent: line 8 would contain only 3,656 pixel bytes, and every 8th line would lose its rightmost ~21 px (color) or 192 px (simplex gray) / 384 px (duplex-300-gray rear) — a glaring defect that verified-live gray scans do not show, whereas treating the remainder as pixels produces the verified-correct images.

Consequences:

- `driver/d600_image.py:111-190` rendering the trailer as pixels is **[LIKELY] correct behaviour with wrong documentation**. Do **not** "fix" it by stripping the trailer.
- The real defects are naming (`pix_len`/`st_len`, "Status:" hex print) and short-read handling: a zero-padded or truncated "status" chunk is a corrupted/misaligning chunk of image (Section 5.1).
- Decoder mapping of the segment, for the record: simplex-300-color line bytes 3,656–3,719 (px ~1218–1239); duplex-300-color h1 px ~1197–1239; simplex-600-color px ~2437–2479; simplex-300-gray rightmost 192 px; duplex-300-gray rear rightmost 384 px; duplex-600-color h1 px ~2394–2479; duplex-600-gray rear rightmost 256 px.

**Settle it [needs live or archived raw]:** scan a target with fine detail extending to the right edge (or inspect an archived `.bin`). Check whether bytes at block offset `pix_len..blk_len-1` continue image content — correlation with line 8's preceding pixels and with lines 7/9 at the same x — versus a constant/structured status pattern repeating across blocks. Entropy check: status repeats; pixels do not. Until settled, SSOT must carry both readings flagged as unresolved; after settling, update SSOT §2/§8 and rename fields in code with a comment citing the evidence. This is the single most important protocol fact to pin down in this document.

### 2.5 Trailing-block counting convention

**[FACT]** PC code polls EP once at the top of each block iteration, before issuing that block's `0x82` command. On first `0x20` at block *k* (k≥10): `trailing_left = N`; block *k* is read; at the end of each iteration including block *k*, `trailing_left -= 1`; break at 0. Total blocks read from *k* inclusive = exactly N; blocks after *k* completes = N−1 (`d600_driver.py:862-871,918-922`). Firmware optical/trailing exits have the same inclusive flavour: the dark EOP block is delivered to the callback before exit, so the uploaded stream includes 1 (@300) or 2 (@600) empty tail blocks for the receiver to trim.

**[FACT]** SSOT wording ("read 26 trailing blocks", "40 trailing blocks after EP 0x83 = 0x20") does not define the reference block. Since all modes verified live with the current code, the current count is empirically sufficient; the risk is a reimplementation following SSOT text literally and landing N±1 relative to PC. Polling once per block also quantizes true trailing-edge position to ±1 block (8 lines) run-to-run regardless of counter.

**[FACT]** The `block_idx >= 10` guard (PC) / `>= 15` (firmware EP fallback) discards a genuine early `0x20` and restarts the watch; the event will not re-fire. For card-sized media whose trailing edge clears the sensor early, EOP is missed entirely and the scan runs to `max_blocks`. **[PROPOSAL]** Replace the block-count guard with a paper-presence precondition (bite completed + paper seen, or a much smaller threshold) — threshold value needs live short-media tests, do not invent it.

**[PROPOSAL] SSOT wording** (adopt only after live confirmation of the convention):

> Trailing blocks: the host polls EP 0x83 between blocks. Let block *k* be the first block whose `0x82` command is issued after a poll returns a byte with bit `0x20` set. The host reads blocks *k … k+N−1* inclusive (N = 26 simplex-300, 52 simplex-600, 40 duplex-300, 80 duplex-600; gray = color at same dpi/duplex), then stops and ejects. Polling once per block means the trailing edge may have cleared up to one block earlier; N is verified sufficient with this convention. Firmware must use the same inclusive convention.


---

## 3. EOP deep dive

### 3.1 Ranked hypotheses

**H1 — State-change semantics + stop/start halt/flush/clear re-reporting latched state, no level confirmation. [LIKELY, leading]**
EP `0x20` is explicitly "state changed"; firmware repeatedly halt/flush/clears and restarts the watch around bite/pre-stream/scan; the queue carries no phase/timestamp; first `0x20` was historically trusted. PC has no equivalent pre-scan watch teardown. Endpoint clear resets data toggle — a classic trigger for a device to re-report existing state on resubmission.

**H2 — Sensor LED power/arming floats under CIS lamp/PWM. [HYPOTHESIS]**
Arming happens only at connect; pre-stream rewrites lamp/PWM registers (`0x6C`/`0xA6` and neighbours); B21 pulses at exactly 16 ms = `bInterval` in idle with and without paper; `MOTOR_BUSY` also behaves differently on ESP32 (48 ms vs ~1.65 s), suggesting a device-level state/timing perturbation shared across observables. No register has been isolated as the sensor-LED power bit.

**H3 — Full-Speed vs High-Speed GL843 timing/FIFO/motor cadence. [HYPOTHESIS]**
ESP32 is 12 Mbps Full-Speed; vendor captures are High-Speed. Other FS peculiarities are already documented (shading padding NAKs, `docs/ESP32_ARCHITECTURE.md:19-28`). Premature block indices are not proportional to page length and scatter within one mode (493 and 1145), which fits timing/state sensitivity better than a fixed geometry error. Confounded with H1/H5 because host and lifecycle change together.

**H4 — Interrupt transfer size (1 B vs 8 B). [HYPOTHESIS, weaker]**
Windows requests 8, Linux requests 1 and works on PC; firmware requests descriptor MPS. If descriptor MPS is 1, firmware already resembles Linux. Babble/truncation on DWC2 is conceivable only if the device sends more than requested. Descriptor values must be logged per run before this can be ranked properly.

**H5 — Watch re-arm/queue behaviour. [LIKELY contributor]**
Single transfer, zero-timeout queue send with silent drops, queue reset only on fresh start, drain only at block boundaries, stop returning after 250 ms regardless of callback, stale events surviving into the next scan/idle period (`gl843_driver.c:77-96,678-717`). Explains misattribution and missing EOP; alone it does not generate a device-side event, so it pairs with H1.

**H6 — Control/bulk contention. [HYPOTHESIS, likely late rather than early]**
Contention delays delivery; premature mid-page events require device-side generation or earlier generation misattributed by H5. Partial contribution possible: per-block control traffic (`READ_EXT(0x20)` in the scan loop) and 16 ms `bInterval` are comparable to block period.

**H7/H8 — Interface/alt-setting; polarity. [Evidence against]**
Claim is interface 0 alt 0 as on PC; button via EP works in idle; bulk/control work; intake active-low and button active-high are verified; EP bit is a mask, not a level. Keep only as residual descriptor-dump checks.

**Missing discriminator in existing history:** B21/R41 values at the moment of premature events. The `b5282a1` debug log that would have shown them was not preserved in the repo. B21=`0x20` at event time (paper still present) ⇒ semantics/watch (H1/H5). B21=`0x00` (sensor really sees empty) ⇒ power/FS (H2/H3). Note mid-scan B21/R41 polling is unsafe (image corruption); the diagnostic design below obtains the equivalent information without it — timestamped EP events by phase plus optical tail statistics.

### 3.2 What the current optical EOP does, exactly

**[FACT]** Pseudocode from `gl843_driver.c:853-969`:

```
seen_paper=false; dark_streak=0; trailing_left=-1
dark_stop = is_600dpi ? 2 : 1
for block_idx=1..max_blocks:
  if trailing_left<0:
     drain int queue; if !seen_paper && (ev&0x20) && block_idx>=15:
         trailing_left=trailing_blocks; stop draining
  issue scan_cmd; read pix_len; read st_len (short -> zeros, OK)   // see 5.1
  mean_p = mean(all pix bytes)
  line_bytes=(pix+st)/8; tail = pix[6*line_bytes .. 7*line_bytes)
  tail_mean=mean(tail); tail_gt20=count(tail byte>20)
  if !seen_paper && mean_p>=10.0: seen_paper=true; dark_streak=0
  elif seen_paper && block_idx>=15:
     dark_streak = (tail_mean<4.0 && tail_gt20*100<line_bytes) ? dark_streak+1 : 0
  deliver block to callback (abort -> exit OK)                     // see 5.2
  if seen_paper && dark_streak>=dark_stop: exit OK   // optical EOP
  if trailing_left>=0 && --trailing_left<=0: exit OK // trailing EOP
exit OK  // max_blocks, indistinguishable                        // see 5.2
```

Failure modes:

- **Single-block stop @300 dpi.** One dark tail line after block 15 ends the scan: dark band, photo with dark border reaching the tail line, glossy media reflecting away from CIS **[HYPOTHESIS]**, or a transient dark block truncates the page. @600 requires 2 consecutive blocks (16 lines).
- **`seen_paper` gate.** Whole-block mean ≥10. Very dark/black media may never set it → optical EOP disabled → EP fallback + trailing, or `max_blocks` feeding empty rollers (400 button / 3200 web). Conversely bright roller reflection/noise mean ≥10 before paper **[HYPOTHESIS]** arms optical EOP early; block-15 gate is the only protection, so media shorter than 15 blocks (120 lines, 0.4″ @300) cannot EOP optically before block 15 regardless.
- **Tail-only sampling.** Only line index 6 of 8 is examined; decision leads/lags the true edge by up to a block. Dark tail with bright earlier lines still stops.
- **Duplex combined tail.** Tail line contains both sides; one bright side can mask the other. Both sides exit simultaneously physically, so main risk is threshold-crossing shift with one dark-printed side + one white side. Per-side statistics need the duplex line layout confirmed (Section 2.4/5.6).
- **Threshold sensitivity.** `tail_mean<4.0` **and** `<1%` bytes >20 (strict inequality). No hysteresis, no per-mode/per-side thresholds, no adaptation to LED ageing/temperature **[HYPOTHESIS]**. `mean≥10` seen-paper vs `tail_mean<4` empty leaves a 4–10 dead zone where neither transition fires.
- **Stream includes empty tail blocks.** Dark EOP block(s) are delivered before exit; receiver must trim. Trailing path counts the trigger block inclusively (Section 2.5).

**[PROPOSAL] Optical improvements, all pending live media matrix:** minimum 2–3 dark blocks at all dpi; examine multiple lines per block (e.g. last 4 lines, or per-line dark fraction); `seen_paper` criteria beyond whole-block mean (e.g. max/percentile — values to calibrate, not invent); per-side duplex tail stats once layout is confirmed; log tail stats every block near EOP for offline threshold tuning; static assert on tail geometry per profile. Offline test ideas with synthetic blocks are in Section 7.3.

### 3.3 Common protocol for all EOP experiments

**[PROPOSAL]**

- **Media:** same marked 20 cm receipt first (known Windows EP blocks 266/282), then A4 and 10×15 cm only after the mechanism is identified. Mark leading/trailing edge and orientation; record result image length.
- **Mode:** simplex 300 color first; repeat key cells in simplex 300 gray and duplex 600 color (premature blocks were mode-dependent).
- **EOP safety:** diagnostic builds make EP **observe-only**; stop by optical EOP or pre-set `max_blocks` ceiling so a spurious EP cannot truncate or alter eject distance. Passthrough eject initially; no reverse-eject testing until EOP timing is known.
- **Controls:** same power state, cable, sheet, insertion depth, bite procedure, pre-stream sequence, upload on/off, ambient light. Interleave A/B/A/B, never all-A-then-all-B. Record cold-boot vs warm, paper clamped before connect or not.
- **Repetitions:** ≥10 scans/cell screening; ≥20/cell before claiming elimination of an intermittent event. Idle tests ≥5 min/cell, ≥3 separate power cycles.
- **Primary endpoint:** first EP `0x20` timestamp/phase/block, all subsequent EP bytes, optical dark block, descriptor speed/MPS/`bInterval`, final image length. B21/R41 only where safe (idle/pre/post — never mid-stream).
- **Premature definition:** EP `0x20` before the HS/PC baseline trailing-edge window for the same sheet/mode, or while tail-line optical data still clearly shows paper beyond mode trailing distance. Pre-register the window from HS baseline runs.
- **Universal stop conditions:** jam/skew, roller chatter, unexpected rear exit, motor stall/heat/smell, bulk timeout/short read, repeated endpoint errors, paper position where reverse eject grip is unpredictable. Stop, safe-stop, do not pull against energized rollers; power down if jammed.

### 3.4 Experiment matrix

#### (a) PC Full-Speed via USB 1.1 hub — the speed discriminator

- **Setup:** existing PC driver, same PC/sheet/mode, interleaved arms: direct High-Speed, through a true USB 1.1 Full-Speed hub, direct again. Verify negotiated speed from OS/descriptor logs; do not assume hub behaviour. Windows 8-byte watch and Linux 1-byte watch as separate arms if both available.
- **Controls:** no driver/watch-lifecycle change. EP observe-only diagnostic variant if available; otherwise record truncation block + image length.
- **Log:** negotiated speed, EP MPS/`bInterval`, watch start time, every EP byte/block, offline optical tail stats from raw, block cadence, bulk/control errors.
- **Predictions:** H1/H5 → PC FS stays clean (no idle watch teardown). H2 → reproduces only if slower pre-stream timing triggers lamp interaction. H3 → premature at FS, clean at HS. H4 → Windows/Linux differ. H6 → late/clustered events at FS. H7/H8 → no change (log descriptors to prove it).
- **Decision rule:** reproducible premature only at FS ⇒ H3/H6 rise, H1 alone insufficient. Clean FS ≥20 runs while ESP32 reproduces ⇒ speed alone insufficient; prioritize H1/H5/H2.
- **Safety:** hub must supply stable VBUS; stop on disconnect/re-enumeration during motor motion; catch short media at rear (passthrough).

#### (b) Continuous-watch diagnostic firmware

- **Setup:** watch starts once after enumeration/arming, never stops through idle → bite → pre-stream → scan → eject → idle. Callback enqueues timestamped records `{t_us, byte, actual_bytes, status, phase, block_idx_snapshot}`; drained/logged in every phase. EP observe-only; optical/`max_blocks` stops.
- **Controls:** runtime/compile flag selecting current stop/start lifecycle vs continuous; interleave; same sheet/mode/upload.
- **Log:** every EP event + phase transitions, submit/resubmit failures, queue drops, R41/B21 idle/pre/post only, register writes as issued by existing sequences, per-block optical stats.
- **Predictions:** H1 → "premature" transition actually occurs during bite/pre-stream or right after a state change; no unexplained mid-scan `0x20`. H2 → events cluster at lamp/PWM writes in pre-stream. H3 → mid-scan events persist, no phase/lamp correlation. H4 → no change. H5 → timing/count stabilizes. H6 → correlation with bulk/control/upload bursts. H7/H8 → no effect.
- **Decision rule:** continuous watch eliminates mid-scan first-`0x20` or reveals pre-scan origin in ≥90% of previously premature runs ⇒ H1/H5 confirmed as necessary mechanism. Identical mid-scan events ⇒ H1/H5 not sufficient.
- **Safety:** callback never blocks; queue overflow counted, never backpressures USB.

#### (c) No-clear A/B

- **Setup:** three arms, otherwise identical: current halt+flush+clear; halt+flush without clear; inactive-flag-only/no-halt if ESP-IDF transfer ownership permits safely (≈continuous). Timestamped queue from (b) in all arms.
- **Controls:** same stop/start points as production; do not change `num_bytes`, cadence, lamp sequence, EOP logic.
- **Log:** stop/start timestamps, callback status on halt/cancel, resubmit result, first EP after each restart, phase/block, MPS.
- **Predictions:** H1 → clear arm re-reports latched state; no-clear/continuous do not. H2 → events follow lamp writes regardless. H3 → all arms premature at similar blocks. H5 → halt/flush arms differ from continuous; clear-specific difference separates H1 from generic H5. H4/H6/H7/H8 → no clear-specific effect.
- **Decision rule:** premature high only with clear ⇒ H1 confirmed. High with halt/flush, low continuous ⇒ H5. Equal ⇒ reject clear as primary.
- **Safety:** if no-clear leaves endpoint halted and transfers stall, abort arm, safe-stop, re-enumerate/power-cycle before next run.

#### (d) Lamp/arming A/B at idle

- **Setup:** no scan, no motor feed. Idle states: (1) after arming write; (2) after safe-stop values; (3) after existing pre-stream lamp/PWM portion **only if** it can be replayed without motor/feed commands; (4) eject lamp state `0x6C=0x80`. Each with slot empty and paper clamped after normal bite. Reuse only register values already in repo sequences; record exact writes.
- **Controls:** continuous timestamped watch. Poll R41/B21 at fixed cadence, plus a no-polling sub-arm (does control polling itself induce pulses?). Controlled insert/remove and button press at marked times.
- **Log:** EP bytes/timestamps, B21/R41 samples, exact register writes, paper state, time since arming, power-cycle count.
- **Predictions:** H1 → EP right after watch restart/clear, not after lamp write under continuous watch. H2 → EP/B21 pulses begin/change rate after lamp/arming change with paper state fixed. H3 → idle FS pulses; compare PC FS/HS idle. H5 → events at watch start/stop. H6 → pulses correlate with polling cadence; no-poll arm quiet. H4/H7/H8 → no lamp effect.
- **Decision rule:** reproducible transitions time-locked to lamp/arming writes, fixed paper state ⇒ H2 confirmed. Quiet idle in all lamp states ⇒ H2 unlikely as sole cause.
- **Safety:** limit lamp-on idle duration, monitor heating, no motor commands, no insert/remove while rollers energized, restore safe-stop/arming state after each cell.

#### (e) `num_bytes` 1 vs 8 A/B

- **Setup:** diagnostic firmware forces interrupt `num_bytes=1` vs `8` regardless of descriptor MPS; continuous timestamped watch; EP observe-only. Record descriptor MPS/`bInterval`, actual bytes, status, all returned bytes hex per completion.
- **Controls:** continuous lifecycle (removes H1/H5), same sheet/mode/cadence. Buffer ≥ requested size — never request more than allocated.
- **Predictions:** H4 → one size eliminates premature/duplicate events or reveals extra explanatory bytes. All other hypotheses → events persist identically.
- **Decision rule:** only reproducible size-dependent timing/count change supports H4. Identical bytes/timing rejects H4 as primary.
- **Safety:** abort on endpoint stall/error storms.

#### (f) Cadence/chunk variation

- **Setup:** continuous-watch diagnostic, EP observe-only. Arms: current chunking/cadence; added inter-block delay **[PROPOSAL values: 5 ms, 20 ms]**; smaller bulk chunk **[PROPOSAL: 4 KiB vs current 16 KiB cap]**; upload on vs off/local only. Keep per-block `READ_EXT(0x20)` initially (part of existing loop); omitting it is a separate arm only after protocol-safety review.
- **Controls:** same media/mode/total blocks; measure actual block period and bulk times, not just requested delay.
- **Log:** per-block start/end, bulk chunk sizes/times, control times, upload backpressure, EP timestamps relative to block/control/bulk boundaries, optical stats.
- **Predictions:** H3 → premature block shifts with cadence/chunk or disappears at reduced FS load. H6 → events cluster after control/bulk/upload stalls. H1/H5/H2/H4 → no cadence effect under continuous watch (H5: attribution improves, occurrence timestamp unchanged).
- **Decision rule:** dose-response with delay/chunk/upload ⇒ H3/H6. Occurrence invariant in paper-distance terms ⇒ sensor/state semantics.
- **Safety:** slower cadence keeps motor/lamp active longer; cap total scan time/`max_blocks`; monitor heat/jam. Do not vary motor step timing or pre-feed distances here.

### 3.5 Logging schema and diagnostic-build outline

**[PROPOSAL]** JSONL, one record per event/phase/block (CSV acceptable if flattened; JSONL preserves raw bytes/status).

Required fields:

- Run header: `run_id`, `fw_git_sha`, `host` (`esp32|pc-win|pc-linux`), `usb_speed`, `ep83_mps`, `ep83_binterval`, `int_num_bytes_req`, `watch_lifecycle`, `stop_mode`, `media_id`, `mode`, cold/warm boot.
- Per record: `t_us` monotonic (`esp_timer_get_time()`; PC `time.monotonic_ns()`/QPC), optional `t_wall_iso` for correlation only; `phase` (`connect|arm|idle|bite|pre_stream|scan|trailing|eject|safe_stop`); `event` (`watch_start|watch_stop|ep83|block|reg_write|poll|state_transition|error`); `block_idx`, `max_blocks`.
- EP: `ep_byte_hex`, `ep_actual_bytes`, `ep_status`, `queue_depth`, `queue_drops`, `resubmit_result`.
- Sensors: `b21_hex`, `r41_hex`, `sensor_sample_context` (`idle|pre_scan|post_scan`) — normally `null` mid-scan.
- Motor/lamp: `motor_state`, `steps`, `saw_busy`, `busy_clear_ms`, `min_ms_floor`, `reg_6c`, `reg_a6`, `arm_state` as issued by code, not invented readbacks.
- Optical: `mean`, `min`, `max`, `tail_mean`, `tail_pct_gt20`, `seen_paper`, `dark_streak`.
- Bus: `bulk_bytes`, `bulk_ms`, `ctrl_op`, `ctrl_ms`, `upload_backpressure_ms`.

Illustrative rows — **not measurements**:

```json
{"run_id":"ILLUSTRATIVE","t_us":123456789,"phase":"pre_stream","event":"ep83","block_idx":null,"ep_byte_hex":"0x20","ep_actual_bytes":1,"ep_status":"COMPLETED","b21_hex":null,"r41_hex":null,"seen_paper":false}
{"run_id":"ILLUSTRATIVE","t_us":124000000,"phase":"scan","event":"block","block_idx":112,"mean":181.2,"tail_mean":176.0,"tail_pct_gt20":98.0,"seen_paper":true,"dark_streak":0,"bulk_ms":25}
```

**Diagnostic diff — change [PROPOSAL]:** timestamped event struct replacing byte queue (count drops; log actual bytes/status/all bytes); flags `watch_lifecycle=current|continuous`, `stop_mode=halt_flush_clear|halt_flush|none`, `int_num_bytes=descriptor|1|8`, `ep_eop=observe_only|fallback|primary`; phase-transition + descriptor logging in every run header; per-block optical + bulk/control timing; optional inter-block delay and bulk-chunk cap parameters.

**Do not change:** pre-stream sequences, shading payloads, motor bite/eject curves, trailing profiles, optical thresholds, safe-stop values. No mid-scan `READ_EXT(0x21)`/`write_indirect(0x41)` except an explicitly sacrificial image-corruption-accepting test. No new register constants. No reverse-eject enablement inside EOP diagnostics.

### 3.6 Proposed EOP state machine — pending live verification

**[PROPOSAL]** Treat EP as a candidate, optical data as confirmation, trailing distance as a hypothesis to validate — never an irreversible stop on EP alone.

States: `IDLE_EMPTY → PAPER_CLAMPED → PRE_STREAM → SCAN_SEEK_PAPER → SCAN_PAPER_SEEN → EP_CANDIDATE_TRAILING → OPTICAL_EOP → EJECT → SAFE_STOP`, plus `SCAN_BLACK_MEDIA_FALLBACK` and `ERROR_SAFE_STOP`.

- `SCAN_SEEK_PAPER`: `seen_paper = mean>=10`. EP `0x20` before block 15 logged/ignored for EOP. Paper seen → `SCAN_PAPER_SEEN`.
- `SCAN_PAPER_SEEN`: optical dark rule authoritative. EP `0x20` creates `EP_CANDIDATE_TRAILING`, `trailing_left = mode_trailing` (26/40/52/80, Section 2.3), without stopping.
- `EP_CANDIDATE_TRAILING`: decrement per block. Optical dark-stop → `OPTICAL_EOP`. Trailing expires while tail still clearly shows paper → candidate declared spurious, logged, return to `SCAN_PAPER_SEEN`; require later EP candidate or optical EOP. Ambiguous tail → continue to optical dark or `max_blocks`.
- **Level confirmation:** never poll B21/R41 mid-stream. Optical confirmation during streaming; B21/R41 after streaming stops, diagnostics only.
- `SCAN_BLACK_MEDIA_FALLBACK`: `seen_paper` never true → retain current fallback `EP 0x20 && block>=15 → trailing`. EP silent → stop at `max_blocks`, flagged `eop_source=max_blocks`, never success-equivalent.
- **EP silent, paper seen:** optical stops normally; log `ep_silent=true`.
- **Repeated spurious EP:** after a rejected candidate, optionally require optical dark or a second EP after a minimum paper-distance interval **[PROPOSAL: interval calibrated live; do not hardcode from theory]**.
- **Eject coupling:** passthrough default. Reverse eject only when EOP source/margin known and paper still in pinch-roller grip; retain saw-busy logging + `min_ms` floor; never safe-stop on first `MOTOR_BUSY=0` before the floor.

```c
state = SEEK_PAPER; seen = false; trailing_left = -1; ep_candidate_block = -1;
for block_idx in 1..max_blocks:
    drain_timestamped_ep_events() // log all; candidate only if byte & 0x20
    read_block(); compute mean/tail_mean/tail_pct_gt20
    if !seen && mean >= 10: seen = true; state = PAPER_SEEN
    if ep_candidate && block_idx >= 15 && trailing_left < 0:
        trailing_left = trailing_blocks(mode); ep_candidate_block = block_idx
    dark_streak = (seen && block_idx>=15 && tail_mean<4 && tail_pct_gt20<1)
                  ? dark_streak+1 : 0
    if seen && dark_streak >= (is600 ? 2 : 1): stop(EOP_OPTICAL); break
    if trailing_left >= 0 && --trailing_left == 0:
        if !seen: stop(EOP_EP_BLACK_MEDIA_FALLBACK); break
        if tail_still_paper(): // inverse of calibrated dark rule, live-tuned
            log_spurious_ep(ep_candidate_block); trailing_left = -1; continue
        // ambiguous tail: continue until optical dark or max_blocks
    if block_idx == max_blocks: stop(EOP_MAX_BLOCKS_FLAGGED)
eject_passthrough_or_verified_reverse(); safe_stop()
```

**[LIKELY]** Robust even if H1/H2/H3 stays unresolved: false EP cannot truncate a visibly present page; silent EP cannot prevent optical stop. Residual risk: black/very dark media, bright transport background in tail — live calibration required. Host-side unit tests for this machine with synthetic event/block streams are specified in Section 7.3; implement the machine as a pure function over (event, block stats) so it is testable without USB.


---

## 4. Firmware correctness findings (ESP32-S3)

Grouped counts from the audit pass: 54 firmware findings, 34 Python/sidecar findings (Section 5); some overlap, some minor. Below are the ones that affect scan integrity, reliability, or debuggability. Security items are in Appendix A only.

### 4.1 USB transfer lifetime — stack context use-after-return [FACT, critical]

`sync_xfer_ctx_t ctx` is a stack local whose address is stored in `xfer->context`: control path `gl843_driver.c:286-315` (wait 2500 ms, halt/flush/clear + 100 ms grace, return `ESP_ERR_TIMEOUT`); bulk OUT `:~389-404`; bulk IN `:~438-454`. `sync_xfer_cb` (`:68-75`) dereferences `ctx` and gives `ctx->done_sem`. If the callback has not run within the 100 ms grace, the function returns, the frame is reused, and a late callback writes into dead stack and gives semaphores from a stale context — **[LIKELY]** also corrupting the next transfer's synchronization; the shared `s_*_xfer` objects are reused while the host stack may still own them.

- **Fix:** heap/static per-transfer context with generation counter; do not return until callback observed or transfer provably cancelled (confirm ESP-IDF endpoint-flush semantics); on timeout quarantine the transfer object, never reuse until callback; or allocate fresh per operation. USB mutex (4.2) is a prerequisite.
- **Test:** host fake-USB delaying callback past timeout+grace, ASan, assert no use-after-return; CI build; live disconnect/stall during ctrl and bulk, then rescan.
- **Risk:** medium, touches all USB paths. Design + host tests safe offline; final cancel semantics **need live**.

### 4.2 No USB mutex; DEV_GONE closes handle under in-flight transfers [FACT, critical]

Globals `gl843_driver.c:39-55`, no mutex in the file. `client_event_cb` DEV_GONE (`:~158-172`) releases interface, closes and nulls `s_dev_hdl` from the USB client task while main may be inside submit/bulk using it and `int_xfer_cb` may resubmit. `gl843_is_connected()` (`:261-264`) is check-then-use everywhere. Today main is the only regular caller, which limits but does not eliminate the race — DEV_GONE and the interrupt callback are the other actors.

- **Fix:** one USB mutex around every submit/wait and claim/release/close (callbacks must not take it); DEV_GONE marks state and defers close until in-flight count is zero; reference-count the handle.
- **Test:** host concurrency test; live unplug mid-scan/mid-bite/mid-eject, replug, rescan. **Needs live** for replug behaviour.

### 4.3 Interrupt watch races [FACT]

`int_xfer_cb` (`gl843_driver.c:77-96`) resubmits if active+connected; start with transfer in flight sets active and returns **without queue reset** (`:678-703`); stop waits ≤250 ms then returns regardless (`:705-717`). Races: (a) late callback after stop sees active re-set by a later start and resubmits/queues stale event into next scan; (b) pre-stop events consumed as fresh; (c) once `trailing_left>=0` the queue is no longer drained (`:867`), events accumulate (depth 8) and survive into idle/next scan; (d) `volatile bool` flags are not a synchronization proof across cores **[LIKELY]** benign for byte flags, unproven. Queue-full drops are silent (`xQueueSend(...,0)`, `:82`).

- **Fix:** watch state machine with generation; stop waits for callback or quarantines; always drain on start; timestamp/sequence events (also the EOP diagnostic requirement, Section 3.5).
- **Test:** host interleaving simulation; live button/paper events across scan boundaries. Logic safe offline; event semantics **need live**.

### 4.4 Short status read zero-padded into a "good" block [FACT]

`gl843_driver.c:898-905`: status read failure/short → log, `memset(st_buf,0,st_len)`, `err=ESP_OK`, discarding even partial bytes received. Block counted, delivered, uploaded, snapshotted. Per Section 2.4 those bytes are **[LIKELY]** image tail, so this fabricates a black notch and masks framing desync; if short means misalignment, every subsequent block is garbage yet the scan "succeeds". Each occurrence can also burn the full 2500 ms block timeout.

- **Fix:** propagate error, or explicit `status_valid=false` in callback/result. Never fabricate bytes. If SSOT ever proves status optional, mark it in-band per protocol, not zeros.
- **Test:** host fake short-read; live frequency check. Low code risk; may turn "working" scans into errors — that is the point. **Needs live** to know frequency.

### 4.5 Termination reasons indistinguishable [FACT]

Scan loop exits `ESP_OK` for optical EOP (`:958-962`), trailing EOP (`:963-969`), callback abort including Stop and ring-write failure (`:951-956`), and `max_blocks` exhaustion (`:866`). `gl843_run_block_scan` returns only `esp_err_t` (`:974-984`). Caller `execute_scan_job` (`main.c:~340-380`) therefore ejects on abort/max-blocks if configured, finishes ring as non-aborted, reports success unless uploader failed. `max_blocks==0` returns OK with zero blocks and still ejects if requested.

- **Fix:** `gl843_scan_result_t { reason: OPTICAL_EOP/TRAILING_EOP/MAX_BLOCKS/ABORTED/ERROR, blocks, err, eop_source }`; main decides eject/upload-finalize per reason; reject `max_blocks==0`; surface reason in `/api/status` and upload headers **[PROPOSAL header name to agree with receiver]**.
- **Test:** host loop tests per exit; live long page vs Stop. **Safe without hardware** except eject-on-abort policy.

### 4.6 Caps: button 400 vs web 3200 [FACT]

Button scan `execute_scan_job(...,400,...)` (`main.c:~470-480`); web/default `max_blocks=3200`; serial CLI default 400. 400 blocks = 10.67″ @300 but 5.33″ @600 — a 600-dpi A4 button scan truncates silently (and per 4.5, "successfully"). 3200 blocks is effectively unbounded.

- **Fix:** one named cap per dpi derived from maximum page length in SSOT; surface truncation via 4.5. Correct cap **needs SSOT/live**; arithmetic host-testable.

### 4.7 Uploader lifecycle [FACT]

`uploader.c:86-215` (`run_upload`): `s_uploading=true` at entry, reset only on HTTP-open failure and normal completion — **not** on OOM (`:95-102`), no-URL (`:104-115`), or client-init failure (`:~125-132`); health probe then returns forever and server-ok status freezes. Uploader starts **before** pre-stream; first `ring_stream_read(...,15000)` therefore covers connect + full calibration + first block; no-URL path reads at 5000 ms — if pre-stream exceeds that, drain exits "saved locally" and the producer later fills the 4 MB ring and aborts the scan on write timeout. No retry anywhere. `uploader_wait_done(30000)` timeout leaves the task alive; next scan resets ring and overwrites mode/side/color while the old task may still read/write; old task later gives `s_done_sem`, so the **next** wait can return immediately with stale/mixed result. Extensions: `fetch_headers` return ignored; HTTP status 0 generic; `s_res` unmutexed; `uploader_start` cannot report busy; health probe and test-connection can run concurrently with upload (three HTTP clients, shared `s_server_ok`).

- **Fix:** single-owner state machine (IDLE/OPENING/STREAMING/DONE/ERROR), one exit path resetting state, start only from IDLE returning busy, generation-tagged completion, first-byte deadline starting after pre-stream (or producer "streaming" signal) separate from inter-chunk deadline, bounded retry with backoff before first byte; after bytes sent, retry only if receiver supports idempotent re-upload (protocol decision with sidecar, Section 5.5).
- **Test:** host fake ring/HTTP: OOM, no-URL slow producer, open fail, mid-stream fail, wait-timeout + next scan. Live: server down/slow/500, Wi-Fi drop mid-upload.
- **Risk:** medium. State machine safe offline; retry semantics need receiver/live.

### 4.8 Main loop wedging, Stop coverage, passthrough [FACT]

Idle loop (`main.c:~745-760`): poll failure → delay 50 ms → `continue`; command queue, gestures, and Stop never processed while control transfers keep failing. Arming failure retries every 500 ms forever (`:~725-728`); `gl843_wait_connected(UINT32_MAX)` blocks indefinitely disconnected. Queued scan has already set state `SCANNING`, so status lies while wedged.

Stop (`main.c:~285-292`) is observed only per-block in `on_scan_block` and as a queued command after the current job. It does not interrupt pre-stream replay, bite (718 ms settle + sequence), eject (≤8 s motor wait + floor), `uploader_wait_done(30000)`, or the poll-error wedge. Stop issued after scan queued but before job start is cleared by `s_stop_requested=false` at job start. `CMD_STOP` queued behind work later executes as bare `gl843_safe_stop()`. Stop can be dropped if the depth-4 command queue is full (send result ignored).

Passthrough is forced: `.passthrough=true` ignoring the parameter in both scan command constructors (`main.c`), web JS hardcodes it, API parses then main discards. Button rules and eject command honour passthrough. Return-eject via scan API is currently impossible — **[FACT]** API/UI dishonesty, whatever the production preference.

- **Fix:** poll error budget → ERROR state while still draining commands/Stop; cooperative cancel checked in pre-stream steps, bite/eject waits, upload wait; generation-tag commands instead of clearing stop at job start; honour passthrough or remove the parameter everywhere.
- **Test:** host state-machine tests; live Stop during each phase, USB stall. Cancel points inside hardware sequences **need live** validation — stopping mid-sequence must leave the scanner safe.

### 4.9 Snapshot tearing and silent truncation [FACT]

`scanner_app_get_snapshot` (`main.c:165-177`) copies len/mode/ready under mutex, releases it, returns raw buffer pointer. Writer memcpys and increments length **without** the mutex; web download streams from the pointer in 16 KB chunks while a new scan overwrites it. Snapshot silently truncates when full (capacities Section 2.3) yet `snapshot_ready=true` if any bytes. Header comment (`scanner_app.h:~55-58`) acknowledges the weak contract.

- **Fix:** refcount/double-buffer or copy-under-lock with generation; `snapshot_truncated` flag + total bytes; serve immutable copy or reject download during scan.
- **Test:** host concurrent read/write; live download during scan. **Safe without hardware** (PSRAM budget permitting).

### 4.10 Web/config validation and OTA-valid gate [FACT]

- `read_req_body` (`web_server.c:280-297`): timeout → `continue` forever; 15 s is per-recv, no total deadline. OTA handler same. One slow client pins the handler; **[LIKELY]** httpd handlers are effectively serialized, so the whole web API stalls.
- Unbounded `max_blocks` (any positive int) and eject `steps` (any non-negative int); serial CLI casts negative `mb` to huge `uint32_t`. Overflow paths in Section 4.12.
- Malformed JSON/body on scan/eject executes **defaults** (config defaults, `max_blocks=3200`, `passthrough=true`, `steps=0`) and enqueues the command. Config POST correctly returns 400 — make command endpoints match.
- Silent truncation of strings (SSID 32, pass 64, URL 255, token 255, PEM 3839) with no length validation; invalid enums silently ignored; unknown fields ignored; RAM mutated before NVS save, no rollback on failure.
- `esp_ota_mark_app_valid_cancel_rollback()` runs immediately after service start (`main.c:~704-705`), before USB enumeration, Wi-Fi association, or any scan — rollback protection is nearly vacuous for runtime regressions. **[PROPOSAL]** health gate: mark valid after USB claimed or a bounded timeout with web responsive; policy decision, live OTA test with a deliberately broken image.
- Extensions: OTA handler does not pre-check `content_len` vs partition size; reboot-task creation unchecked; test-connection blocks httpd ≤8 s; status polling does not refresh admin-activity timestamp, so on-demand admin UI can auto-stop while watched; `web_server_start/stop` race on `s_srv`; URI registration failures ignored.

Mostly **safe without hardware**; host-test handlers with fake httpd; live slow-client + bad-OTA tests.

### 4.11 Config/NVS bounds [FACT]

Good: v5/v4 load validates magic+length, clamps enums/dpi/button window. Gaps: fixed-size strings memcpy'd from NVS with **no forced NUL termination** (corrupt blob → over-read in `strcmp/strlen/%s`); v3 migration copies rule fields **unvalidated**; save writes core→p4→PEMs→commit, partial failure diverges RAM/NVS, every save rewrites all PEMs (NVS partition 24 KB, `partitions.csv:2`; three 3840-char PEMs + core is a tight fit **[LIKELY]**); oversized stored string → field silently cleared (PEM loss); no hostname/URL-scheme/auth-header validation; null-safety: get checks `s_cfg` not `s_mux`, update/set/reset/to_json check neither — call before init crashes; double-init leaks.

- **Fix:** force termination on load, validate v3 like v5, transactional or honestly-reported save, boundary validation. Host NVS corruption/fuzz tests. **Safe without hardware.**

### 4.12 Eject arithmetic [FACT]

`gl843_driver.c:~735-835`: direction `reg02=0x18` passthrough / `0x1C` return; extra regs except simplex-300-color; `0x6C=0x80` always. Steps: `per_blk = is_600dpi ? 19 : 38`, `extra=1300`; override >0 wins outright; passthrough fixed 2500 steps regardless of page; return `max(3000, blocks*per_blk+1300)` (floor binds ≤44 blocks @300, ≤89 @600; 400 blocks → 16,500 @300 / 8,900 @600; 3200 → 122,900 / 62,100). Cap `min(steps, 0xFFFFFF)` applied **after** multiplication: `blocks_read*per_blk` is `uint32_t` and wraps before the cap for absurd `max_blocks` (unreachable in practice — scan would run forever first), but web eject `steps` override is directly user-controlled to `INT_MAX`, capped to 16,777,215 steps with no physical sanity bound. Scan loop `block_idx<=max_blocks` with `max_blocks=UINT32_MAX` never terminates by count.

Motor wait: latch `MOTOR_BUSY` ≤300 ms, poll 20 ms until idle or 8 s, then floor `min_ms=min(3000, steps/10)` (passthrough 250 ms; return floor 300 ms; cap at steps≥30,000). Busy is **not rechecked** after the floor. Phase always returns `ESP_OK` — `saw_busy=false`, poll errors, 8 s expiry with motor still busy all "complete"; caller safe-stop may cut coils mid-motion. Log always says "Reverse eject complete", even passthrough.

- **Fix:** bound override to a physical cap from SSOT, return busy-timeout error, recheck after floor, honest log text. Arithmetic host-tested; whether 2500 passthrough steps always clears rear pinch rollers for longest/stiffest media, and return-formula accuracy at extremes, **need live measurement**.

### 4.13 Ring stream [FACT]

Core wrap arithmetic correct; binary semaphores + 100 ms polling mask lost wakeups at latency cost. Issues: reset while uploader active (after wait timeout, 4.7) corrupts in-flight stream and does not wake waiters; read returns `INVALID_STATE` on abort even with buffered data (tail discarded — document drain-vs-discard semantics); partial write then timeout leaves partial block in ring; write timeout per call, and `on_scan_block` calls twice (pix 15 s + status 15 s) so one block can stall 30 s; `read(max_len=0)` returns OK/0 indistinguishable from EOF; `init(0)` → modulo-by-zero; re-init leaks; semaphore-create failure leaks buffer. Single producer/consumer by design, nothing enforces it — zombie uploader violates it.

- **Fix:** ownership + generation enforcement, documented abort semantics, init arg validation. Host ring tests. **Safe without hardware.**

### 4.14 Further firmware findings [FACT unless noted]

- **USB driver:** host-init partial-failure leaks, task creation unchecked, re-init undefined, `ESP_ERROR_CHECK` turns it into boot loop. MPS trusted without validation: interrupt transfer allocated 64 B but `num_bytes=s_ep_int_mps` — MPS >64 overflows **[LIKELY]**. Duplicate NEW_DEV overwrites handle (leak); single pending-device slot coalesces rapid plug/unplug. Error mapping collapses stall/no-device/timeout to `ESP_FAIL`, losing recovery information. Ctrl OUT actual length unchecked; ctrl IN short read not an error except 1-byte readers; pre-stream `CTRL_IN` ignores `got`. Bulk OUT timeout is per chunk, not total; `actual_num_bytes` cast to `size_t` unchecked in offset advance; `timeout_ms+500` overflow for huge timeouts. Pre-stream replay trusts generated data: ctrl-pool bounds unchecked, `arg2` truncated to `uint16_t`, bulk blob null unchecked, unknown `op` silently ignored; worst-case pre-stream is minutes (per-step 3 s waits + ctrl timeouts) with no Stop check; normal duration vs uploader 15 s first-read **must be measured live per mode**. `gl843_arm_and_bite`/`gl843_wait_button_press` wait indefinitely — currently uncalled dead exported API with wedge potential. Bite/eject partial failure exits mid-sequence with intermediate register state; safe-stop is caller's job and not all callers do it. `gl843_log_port_diag` reads DWC register at hardcoded `0x60080440` — keep out of production path.
- **Main/state machine:** state advisory, not enforced — scan/bite/eject allowed from `IDLE_EMPTY`/`PAPER_CLAMPED`/`ERROR`; `ERROR` has no recovery transition; ready state after job set from possibly-failed poll with stale `r41`. `execute_scan_job` ignores uploader-start, eject, safe-stop results; `s_active_upload` never cleared after job; snapshot-ready set on scan error if bytes>0. Gesture handling inline blocks polling; triple-click Wi-Fi recovery unavailable in `ERROR`/`DISCONNECTED` exactly when needed; EP edge + bank-0x21 edge can double-count beyond 70 ms debounce **[HYPOTHESIS]**. Supervisor health probe blocks BOOT-button handling/LED up to 8 s; probe is a GET to the upload URL every 20 s (side-effectful if receiver treats GET as action **[HYPOTHESIS]**). Kconfig GPIO ranges include USB 19/20 and strapping pins, unguarded, for BOOT and LED. Serial CLI `sscanf` unchecked beyond mode; overlong lines truncated; passwords/URLs with spaces unparseable. Log ring holds `portMUX` critical section per line and up to 16 KB copy — **[LIKELY]** interrupt latency both cores. `ESP_ERROR_CHECK` on LED init: non-critical WS2812/RMT failure aborts boot.
- **Wi-Fi:** `ap_active=true` set regardless of set-mode/config results; `disable_ap` only in APSTA, flag goes stale; GOT_IP unconditionally disables AP including forced admin AP; STA reconnect immediate, no backoff, races config change; hostname applied at init/reconnect only; SSID/password truncation silent.
- **Partitions/sdkconfig:** two 3 MB OTA slots, no factory; NVS 24 KB (4.11); PSRAM malloc threshold 16 KB puts many allocations in PSRAM.

### 4.15 Timeout/deadline coverage [FACT]

| Wait | Where | Timeout | On expiry |
|---|---|---|---|
| USB connected | `main.c` app_main | ∞ | never; commands starve |
| Ctrl transfer | `gl843_driver.c:303,310` | xfer 2000 ms, wait 2500 +100 grace | timeout; use-after-return risk (4.1) |
| Bulk OUT chunk | bulk_out | caller timeout/chunk +500 +100 | timeout; partial data sent |
| Bulk IN exact | bulk_in_exact | total deadline, wait rem+200 +100 | timeout, partial offset |
| Pre-stream WAIT_REG41 | replay | 3 s each | abort sequence |
| Pre-stream bulk | replay | 5000 ms/chunk | abort sequence |
| Bite bulk | execute_paper_bite | 3000 ms | abort mid-bite |
| Arm/button waits | driver | ∞ while connected | wedge (dead code today) |
| Interrupt stop | stop_interrupt_watch | 250 ms | returns anyway (4.3) |
| Eject motor latch/idle | eject | 300 ms / 8 s + floor ≤3 s | **success anyway** (4.12) |
| Scan block pix/status | run_block_scan | 2500 ms each | pix: error; status: zero-pad continue |
| Ring write pix/status | on_scan_block | 15000 ms each | callback abort → scan "OK" |
| Ring read upload | uploader | 15000 ms (5000 no-URL) | abort stream+scan |
| HTTP open/write/fetch | uploader | 15000 ms client | fail, no retry |
| Upload wait | execute_scan_job | 30000 ms | zombie uploader (4.7) |
| Health probe/test | uploader | 8000 ms | server_ok=false; blocks supervisor/httpd |
| Web body/OTA recv | web_server | 15 s/recv, ∞ total | slowloris pin (4.10) |
| Wi-Fi AP fallback | wifi watchdog | 15 s disconnected | enable AP, errors ignored |
| Admin auto-off | supervisor | cfg 1–120 min | stop httpd; status polls don't refresh |
| Mutexes/queues | everywhere | `portMAX_DELAY` mostly | unbounded if holder wedges |
| LED RMT wait | status_led | 20 ms | ignore |

No global scan/job deadline exists: worst case is `max_blocks × (ctrl + 2.5 s + 2.5 s + ring 30 s)` plus pre-stream/eject/upload-wait — with web `max_blocks` unbounded, effectively forever. **[PROPOSAL]** job-level deadline derived from mode/cap, reported via 4.5 result reason `TIMEOUT`.

### 4.16 Cleanup by exit path [FACT]

- **Pre-stream fail:** safe-stop, ring finish(aborted), uploader already started → abort wakes it; eject skipped; paper stays clamped. Uploader may already have sent HTTP headers; abort breaks chunked body without terminator.
- **Uploader open fail:** ring aborted; pre-stream still runs to completion; first block write fails → abort-as-success; eject runs if configured.
- **Mid-scan pix fail/disconnect:** error exit, safe-stop attempted (fails if disconnected), no eject, partial block discarded, uploaded prefix remains as incomplete chunked POST, snapshot partial but marked ready.
- **Callback abort/Stop/ring fail:** success exit, ring finished non-aborted, eject runs, upload finalized — truncated page indistinguishable from complete.
- **Upload fail mid-scan:** ring abort → producer abort → as above; scan rc OK.
- **Eject fail mid-sequence:** some callers safe-stop, others ignore; state set ready from stale poll.
- **Bite fail:** safe-stop + ERROR in idle path; queued bite path sets ready-empty regardless of paper position.
- **Disconnect mid-anything:** handle closed under in-flight (4.2); queued commands remain and may execute on replug against new paper state — no queue flush on disconnect.
- **Alloc failures:** scan buffers freed correctly; uploader OOM leaks `s_uploading`; host-init partial leaks.


---

## 5. Python driver, decoder, and sidecar findings

### 5.1 Short chunk handling — silent shear [FACT]

`driver/d600_driver.py:887-894`: `status` None/empty → replaced with zero bytes, scan continues to success (black notch in line 8 tail per Section 2.4). Worse: partial non-empty `status` (0 < len < st_len) is appended as-is, **every subsequent block is misaligned** in the output file, and `blocks_read = len(total_data)//blk_len` silently floors. No error either way.

- **Fix:** any short chunk (either read) is fatal-or-retryable block error; never append a partial block. One `bulk_in_exact(blk_len)` if `usbscan.sys` allows — **[needs live check]**, SSOT §8 says two reads are required; keep two reads but validate both lengths and abort/restart block on short.
- **Test:** fake transport returning partial second chunk must not produce a "successful" misaligned file. **Safe without hardware** (validation logic); read-chunking change needs live.

### 5.2 Honest scan result and exit codes [FACT]

`run_block_scan` (`d600_driver.py:860-935`), `main` (`~1000-1004`): `max_blocks` exhaustion without dynamic EOP — including dead watch (5.3) or unfinished trailing countdown — writes file, ejects, returns True, prints success. Short pixel read → return False, **all captured data discarded**, no eject (paper clamped; only `panic_stop` in `finally`). `main()` ignores the return value → exit code 0 even on False. `max_blocks <= 0` writes an **empty file**, ejects, returns True. Failed scan leaves the **previous** raw file at the output path; combined with exit-0, automation will happily decode stale scans.

- **Fix:** result enum (`EOP`/`MAX_BLOCKS`/`TIMEOUT`/`ERROR`); non-zero exit unless EOP (or explicit `--fixed-blocks` completion); save partial capture to `<output>.partial` on abort; write to temp + atomic replace only on success; validate CLI ranges (5.8).
- **Test:** fake-transport termination paths + exit codes. **Safe without hardware.**

### 5.3 Interrupt-watch error silently kills dynamic EOP [FACT]

Linux (`d600_driver.py:480-531`, consumed `:862-871`): callback sets `done=True` for **any** status; `byte` only on success with data. On error/disconnect/cancel, poll returns `None` forever — indistinguishable from "no event yet" — watch never restarted, trailing never set. Initial start failure (`int_watch=None`) likewise silently fixed-blocks. Result: run to `max_blocks` (duplex-600 ≈ 71 MB mostly blank, long motor run), then "success" + eject. Windows twin (`:187-215`): overlapped result failure or zero bytes after event → `None` forever, watch never reposted; start failure silently disables EOP. Restart path is only reached when a *valid byte* arrived.

`stop_interrupt_watch` (`:522-531`): cancel result ignored, wait ≤250 ms, then **unconditionally `libusb_free_transfer`** even if callback has not fired → use-after-free into freed transfer/buffer/state. `close_usb_handles` can run from signal handler with transfer pending.

- **Fix:** tri-state poll (`event`/`pending`/`error`); on error restart N times then abort loudly, or fixed-blocks fallback only with explicit warning + non-success status. On cancel timeout, deliberately leak the transfer (never free) or wait unbounded with event pumping; log it.
- **Test:** fake libusb / extracted state machine: error completion → restart-or-abort; cancel-timeout → no free. Logic safe offline; final validation live (disconnect mid-scan, button mid-scan). Risk medium (async lifetime).

### 5.4 Windows path fragility [FACT]

`d600_driver.py:31-35,78-86,105-215`: `read_overlapped` timeout/error paths `CancelIo` then immediately `CloseHandle(h_event)` and return/raise while the IRP may still reference `OVERLAPPED`/buffer; `CancelIo` also cancels all thread I/O on the handle. Same in `stop_interrupt_watch` (`:210-215`). After a timed-out partial read, next block issues new `0x82` while the cancelled read may still complete and consume bytes → desync **[LIKELY]**. No `argtypes`/`restype` anywhere: `CreateFileW`/`CreateEventW` default to 32-bit `int` return — HANDLE truncation on 64-bit Python; `== -1` check works by accident. Device path hardcodes serial `20130624` (`:35`) — any other unit, or re-enumeration with different instance ID, will not open; no SetupAPI enumeration. `h_event_dev` failure unchecked (`:84`); partial-open handles not closed before `sys.exit(1)`, and `atexit` `panic_stop` may fire on a half-open device.

- **Fix:** prototypes with `HANDLE` restype; `CancelIoEx` + `GetOverlappedResult(bWait=TRUE)` before releasing event/buffer/`OVERLAPPED`; enumerate device interface GUID via SetupAPI; check all four handles; unwind partial open.
- **Test:** Windows-only live scan + forced timeout (unplug mid-block). Code preparable offline; proof **needs live Windows hardware**. Risk medium.

### 5.5 Ignored transfer results; sequence replay [FACT]

Callers ignore return values essentially everywhere: bite (`:575-595`), pre-stream replay (`:762-800`), eject (`:802-845`), block command + `read_ext(0x20)` (`:873-875`), `poll_status_reg` (`:542-545`). Windows `bulk_out` (`:118-124`): single `WriteFile`, short write prints warning, returns truthy — shading/motor truncation proceeds. Linux `bulk_out` (`:427-445`) loops correctly but returns 0 on error, ignored; per-chunk 5 s timeout, unbounded total. Linux `ctrl_out` (`:408-415`) accepts `rc>=0` without `rc==n`. `arm_and_execute_bite` (`:~597-603`) **crashes with TypeError** formatting `st41`/`st21` when either is None — before the `is not None` guards below; any startup ctrl failure hits this.

- **Fix:** primitives raise on error/short, or sequence-level checked results with frame context; abort replay on first failed action naming the frame. Distinguish must-succeed (ctrl_out, bulk_out, `0x82` command) from best-effort sync reads (`read_ext(0x32)`-style may be expected-fail in vendor sequence **[HYPOTHESIS]**) — classify with one live logging run rather than blanket-raising.
- **Test:** fake transport failing at action k → replay aborts at k, panic stop, non-zero exit. Mostly safe offline; sync-read classification needs live.

### 5.6 Decoder geometry and footguns [FACT]

All modes 8 lines/block, height = blocks×8, no front/rear vertical registration offset, no `AREAPAGE`/`OPTICALBLACK` crop. Mirror applied **outside** decode functions (front/simplex mirrored, rear not) in `d600_image.main` (`:240-266`) and `sidecar/decoder.py:92-103`; `decode_raw_stream` (`:193-196`) mirrors simplex. Direct `decode_*` callers get unmirrored front — document or fix the API.

| Mode | Width | Line B | Split | Channel assembly |
|---|---|---|---|---|
| S300 color | 1,240 | 3,720 | — | plain RGB |
| D300 color | 1,240×2 | 7,440 | h0=[0:3720], h1=[3720:7440] | Front=[h0.R,h1.G,h0.B], Rear=[h1.R,h0.G,h1.B] (`d600_image.py:134-135`) |
| S600 color | 2,480 | 7,440 | — | plain RGB |
| S300 gray | 1,240 | 1,240 | — | plain L |
| D300 gray | 1,240×2 | 2,480 | Front=[0:1240], Rear=[1240:2480] | plain L |
| D600 color | 2,480×2 | 14,880 | h0=[0:7440], h1=[7440:14880] | same h0/h1 rule |
| D600 gray | 2,480×2 | 4,960 | Front=[0:2480], Rear=[2480:4960] | plain L |

Notes: pure-Python fallback paths (`:138-157,180-190`) match numpy splits by inspection, untested. S600-color and D300-color share 59,520 B/block — raw length alone cannot identify mode; metadata is load-bearing (5.7). Width 1240@300 = 2480@600 ≈ 4.133″, consistent with `AREAPAGE` width 2480@600 **[LIKELY]**; margins removed heuristically (`autocrop` >2% row/col above 28; sidecar >15% above 36), independently per page, so front/rear sizes can differ; deskew independent. PDF physical size = cropped pixels ÷ DPI, not a paper size. Front/rear images are offset by ~112 lines @300 (224 @600) if the trailing delta equals CIS separation **[HYPOTHESIS]** — absorbed by independent crop; measure live and document in SSOT if registration ever matters.

Simplex-600-gray: driver refuses capture (`resolve_mode_key`, `d600_driver.py:937-950`) but decoder silently mis-decodes as 300 (`d600_image.py:254-255` ignores `dpi600`; `decode_gray_simplex_image` hardcodes 9,920 B/1,240 px). Sidecar meta dpi600+gray+front mode_id 0 decodes as simplex-600 **color**. **Fix:** explicit error on unsupported combination everywhere. Low risk, safe offline, negative test.

### 5.7 Sidecar meta/mode single source of truth [FACT]

`sidecar/decoder.py:42-103`: `dpi600 = meta.dpi>=600 or def_dpi>=600` — header 300 cannot downgrade mode 2/5/6, yet `DecodedPage.dpi = meta.dpi` records the header value, so pipeline kernel choice and PDF DPI use the wrong DPI on conflict. `is_gray` second clause redundant; gray header + color mode ignored; gray mode + color header decodes gray while `meta.color="color"` reaches pipeline as `hw_color`. `is_duplex = def_duplex or side in ("duplex","back")`: `side="duplex"` **upgrades** a simplex mode to duplex geometry — catastrophic mis-decode from one header. Unknown `mode_id` falls back to simplex/color/300 defaults while still honouring header dpi600/side=duplex but not gray — incoherent mix. `side` unvalidated (`"rear"`/`"foo"` → both pages on duplex mode); direct `ScanMeta(side="BACK")` unnormalized. `from_dict` crashes on non-numeric `mode_id`/`dpi`, non-dict JSON — uncaught in worker, job lost. Short/empty raw: decoders return `None`, then `ImageOps.mirror(None)` raises `TypeError`; non-multiple length silently drops trailing partial block (up to 119,039 B) by floor division, no warning anywhere.

- **Fix:** if `mode_id` ∈ 0..6, derive side/color/dpi from it; reject or ignore-with-warning conflicting headers (**confirm firmware header contract first** — if firmware ever sends mode_id=0 with meaningful headers, strict mode-wins breaks it); validate `side ∈ {front,back,duplex}`; typed `DecodeError` on <1 block and non-multiple length (or explicit dropped-bytes log); `page.dpi` from effective geometry.
- **Test:** 7 modes × conflicting headers matrix; short-raw negatives. **Safe without hardware** pending contract check.

### 5.8 Sequence JSON validation — essentially none [FACT]

`execute_exact_pre_stream_sequence` (`d600_driver.py:741-800`). Checked: JSON parses; `frame` vs `max_frame` (simplex-300 only — other modes replay the entire file including any post-stream actions; sampled `exact_300_gray_sequence.json` tail replays register reads at frames 1973–1997 after `wait_reg41` at 1607, harmlessness **[HYPOTHESIS]**). Not checked: top-level schema, required keys (`KeyError` mid-replay), unknown `type` (**silently skipped** — a typo'd action vanishes), `len` field **ignored entirely** (ctrl/bulk lengths never verified against it), hex validity (raises mid-replay after partial hardware configuration), `bReq/wVal/wIdx` ranges (Linux ctypes raises, Windows struct truncates inconsistently), frame monotonicity (`max_frame` break assumes sorted), `wait_reg41` ranges, register-pair semantics, payload existence/size (discovered when reached, after lamps/pre-feed configured), payload paths relative to **CWD** not repo (same for `motor_bite_real.bin`, eject payload, sequence/output paths).

Ordering flaw: `main` runs bite + button wait **before** opening the sequence file. Missing/corrupt sequence or payload is discovered after paper is clamped and button pressed. Output writability checked after scan. `motor_bite_real.bin` opened after FEED 512 already issued (`:588-591`).

- **Fix [highest-value offline item]:** preflight validator before `open_usb_handles`/bite: schema per type, `len` cross-checks, hex/range checks, frame monotonicity, payload existence + exact size vs `len`, paths resolved relative to repo/driver dir, unknown type = error. Standalone CLI usable in CI (Section 7). Validator against all 7 shipped sequences must pass — if any fails, that is a finding. Mutated copies (truncated payload, wrong len, unknown type, unsorted frames) must fail.
- **Risk:** low. **Safe without hardware.**

### 5.9 Timeouts, cleanup, CLI, output handling [FACT]

- Windows `ctrl_out`/`ctrl_in`/`bulk_out` synchronous on non-overlapped handles (`:105-124`): **no timeout**; wedged device hangs driver forever, atexit watchdog never runs, signal handler cannot promptly interrupt blocking ctypes. Linux: ctrl 2000 ms, bulk_out 5000 ms/chunk unbounded total, pixel and status reads each get full `timeout_ms` (per-block worst case 2× CLI help text). Infinite waits: paper removal/insertion, button press/release (`:606-639`); failing ctrl reads spin forever (insertion at 10 ms poll = 300 transfers/sec). `wait_reg41` 3 s deadline (`:786-797`) is the model to copy. Eject 8 s cap prints "complete" regardless; blanket `except` swallows eject errors, scan returns success. Bite has no motor-idle wait after `0f01`.
- `panic_stop` run-once flag (`:548-565`): first failure never retried; flag set even with no device open. Importing the module installs signal handlers + atexit and loads libusb on Linux (`:226-228`) — effectively un-importable for unit tests without refactor (Section 7). Signal handler calls panic+close+`sys.exit(1)` from signal context; close with pending transfer is UB on Linux, overlapped pending on Windows; re-entry risk. Linux open: first VID/PID match wins (two D600s undefined), auto-detach and get-configuration results ignored.
- CLI: `--max-blocks`/`--timeout-ms` accept ≤0; `--no-shading` silently no-ops outside simplex-300-color; `--output` parents not created, truncation only at final write (stale-file trap, 5.2). `d600_image.py`: output dir not created, non-atomic save, partial file on error, `postprocess_image(is_rear=...)` parameter **ignored** (`:55-65`) — rear differentiation silently absent in PC decoder. `bin2pdf.py:48-85`: `--mode-id` discards `--meta` contents without warning, any int accepted, missing input = traceback, non-atomic write, `cv2.imwrite` results ignored. Server env: invalid TTL/port crashes startup; `default_profile` unvalidated; auth token not stripped (trailing space = permanent 401).
- Output: driver buffers whole scan in RAM (~71 MB worst case, acceptable), single plain `open("wb")` — crash/disk-full leaves truncated file at final path, no fsync. Server PDF tmp+replace is the good pattern except tmp in `data_dir`, final in `consume_dir` — cross-filesystem `os.replace` raises `EXDEV` on separate Docker mounts **[LIKELY]**, deterministic tmp name collides on duplicate job_id.

Fixes are mechanical: deadlines + failure counters on all waits, eject timeout = reported failure, guarded signal handling, `argparse` positive-int types, explicit unsupported-combo errors, atomic writes (tmp+`os.replace`, same filesystem) everywhere. Deadline values want one live confirmation; logic safe offline.

### 5.10 Sidecar pipeline, PDF, reprocess, retention, jobs [FACT]

- **Memory:** `process_page` retains `stages` dict even without debug output; `convert_bin_to_pdf` retains decoded pages + finals + streams + PDF simultaneously. `enhance_doc_color` materializes ~6–8 full-res float32 arrays ≈24–32 B/px; duplex-600 page 2480×~7000 ≈17.4 Mpx → ~70 MB per float32 gray array, ~208 MB per float32 color array, peak plausibly >1 GB. `enhance_photo` and `d600_image.postprocess_image` same pattern. Fix: stages only when debug; in-place ops; pointwise transforms (docG stretch+gamma, photo levels/gamma) as uint8 LUTs after percentile computation; per-page process/encode/release. Memory-profile synthetic duplex-600 before/after; pixel-identical (LUT) or ≤1 LSB assertions. Safe offline.
- **PDF:** `pdf_pack.py:33-45` single DPI overwritten per page, one layout for all — latent today (both pages share `meta.dpi`), wrong under 5.7 conflicts, breaks mixed-DPI jobs. Gray always PNG; no ICC/metadata. Fix per-page layout, DPI from effective geometry; MediaBox test 300+600.
- **Reprocess:** `reprocess.py:20-45` no per-file error handling — one corrupt file aborts batch, no failure summary, rerun redoes everything; missing meta silently defaults mode 0 (wrong-geometry decode instead of skip/warn); non-atomic overwrite; no crop/deskew switches. Fix per-file try/except, failure list + non-zero exit, atomic write, warn/skip missing meta.
- **Retention:** default TTL 14 d; purge at startup and after each **successful** job only (exception skips purge). TTL=0 + debug off: failed jobs' raw retained forever. TTL=0 + debug on: raw never deleted. Purge by mtime can delete queued-but-unprocessed jobs under backlog/clock skew; orphan partial uploads and `.tmp` PDFs never purged. Fix: document semantics, purge in `finally`, sweep orphans/tmp, never purge queued jobs' files.
- **Jobs:** unbounded in-memory `asyncio.Queue`, single sequential worker, **no persistence** — restart loses queued jobs, raw remains, no startup rescan/requeue, scans silently never become PDFs. No retry/dead-letter/status endpoint; failure = log line. `job_id = d600_{timestamp_ms}_m{mode_id}`: same-millisecond same-mode uploads collide on bin/meta/PDF paths. Blocking `f.write` in async handler stalls event loop; disconnect leaves partial `.bin`; crash between bin and meta write leaves orphan. Fix: UUID/sequence job_id, startup requeue of raw+meta without PDF, bounded queue with backpressure or depth alarm, tmp-then-rename upload, recorded job outcome (`.status.json` or `failed/` move). Safe offline, risk low-medium.


---

## 6. Correctness bugfix backlog (ranked by scan-integrity impact)

Security is deliberately not ranked here (Appendix A). Each item: evidence, impact, fix outline, proving test, risk, hardware need. **One active step at a time** — pick from the top of the applicable list, finish, verify, then move.

### P0 — silent corruption / false success (fix first; all safe without hardware except where noted)

| # | Item | Evidence | Impact | Fix outline | Proving test |
|---|---|---|---|---|---|
| P0-1 | Honest scan result everywhere | §4.5, §5.2 | Truncated/aborted/stale scans ingested as complete | Result enum + `eop_source`; non-zero exit; `.partial` save; atomic output replace; reject `max_blocks<=0` | Fake-transport termination matrix; host loop tests |
| P0-2 | Short chunk = error, never fabricate/append partial | §4.4, §5.1 | Sheared/black-notched image reported good | Validate both read lengths; abort/restart block; `status_valid` flag if protocol allows | Fake partial second chunk |
| P0-3 | Interrupt-watch error handling | §5.3, §4.3 | Dynamic EOP silently dead; UAF on cancel | Tri-state poll; restart-or-abort; never free uncompleted transfer; queue drain on start; generation | Fake libusb error/cancel-timeout; live disconnect |
| P0-4 | Preflight sequence/payload/output validation | §5.8 | Failure discovered with paper clamped | Validator CLI + CI gate; paths repo-relative; unknown type = error | 7 shipped sequences pass; mutations fail |
| P0-5 | Meta/mode single source of truth | §5.7 | One header mis-decodes geometry/DPI | mode_id wins (after firmware contract check); validate side/mode; typed `DecodeError` | Conflict matrix; short-raw negatives |
| P0-6 | USB transfer lifetime + mutex + DEV_GONE deferral | §4.1, §4.2 | Memory corruption when scanner misbehaves | Heap context + generation + quarantine; USB mutex; deferred close | Host fake-USB ASan; live unplug matrix |

### P1 — reliability (safe offline; live confirmation where noted)

| # | Item | Evidence | Fix outline | Proving test |
|---|---|---|---|---|
| P1-1 | Uploader state machine | §4.7 | Single-owner states, busy return, generation completion, first-byte deadline after pre-stream, pre-first-byte retry | Fake ring/HTTP fault matrix; live server/Wi-Fi faults |
| P1-2 | Main-loop error budget + Stop coverage + passthrough honesty | §4.8 | Drain commands while errored; cooperative cancel points; generation-tagged stop; honour or remove passthrough | Host state tests; live Stop per phase |
| P1-3 | Snapshot generation + truncated flag | §4.9 | Refcount/double-buffer; immutable download | Host concurrent read/write; live download during scan |
| P1-4 | Checked transfer results in PC driver | §5.5 | Raise on must-succeed; classify sync reads live; fix None-format crash | Fake transport fail-at-k |
| P1-5 | Windows prototypes + CancelIoEx + enumeration | §5.4 | HANDLE restypes; cancel+wait; SetupAPI; check all handles | Live Windows scan + unplug timeout |
| P1-6 | Deadlines on all waits; eject timeout = failure | §5.9, §4.15 | Failure counters; generous deadlines; job deadline | Fake wedged transport; live values |
| P1-7 | Caps per dpi; eject override bound; busy recheck | §4.6, §4.12 | SSOT-derived caps; physical override cap; error on busy timeout | Arithmetic tests; live transport extremes |
| P1-8 | Web/config validation; OTA-valid health gate | §4.10, §4.11 | Total body deadline; clamp params; 400 malformed JSON; reject long strings; NUL-force; v3 validation | Host handler/NVS tests; live slow client, bad OTA |
| P1-9 | Sidecar job lifecycle | §5.10 | UUID job_id; startup requeue; bounded queue; outcome record; retention semantics | Restart/collision/failed-job tests |
| P1-10 | Pipeline memory; PDF per-page DPI; reprocess isolation | §5.10 | LUTs, in-place, per-page release; per-page layout; per-file errors | Memory profile; MediaBox; mixed good/bad batch |

### P2 — needs live D600 (do not guess constants)

| # | Item | Evidence | Work | Gate |
|---|---|---|---|---|
| P2-1 | EOP experiment matrix | §3.4 | (a) PC FS hub, (b) continuous watch, (c) no-clear, (d) lamp idle, (e) num_bytes, (f) cadence | Decision rules per experiment; SSOT update only after maintainer-observed runs |
| P2-2 | EOP state machine adoption | §3.6 | Implement as pure function + host tests first; enable observe-only, then active | Spurious EP cannot truncate; black-media fallback verified |
| P2-3 | Optical EOP robustness | §3.2 | Multi-block @300, multi-line stats, seen_paper criteria, per-side duplex | Live media matrix: dark, glossy, short card, photo border, black page |
| P2-4 | Status-trailer fact | §2.4 | Right-edge target / archived raw analysis | SSOT §2/§8 corrected with evidence; rename fields |
| P2-5 | Trailing convention + short-page guard | §2.5 | Adopt inclusive wording; presence-based guard threshold | Boundary tests + live short media |
| P2-6 | Eject adequacy | §4.12 | 2500-step passthrough clearance; return formula extremes; MOTOR_BUSY early-clear cause | Live longest/stiffest media; busy timing logs |
| P2-7 | Pre-stream duration vs upload deadlines | §4.7, §4.14 | Measure per mode; set first-byte deadline from data | Logged durations in SSOT/track |
| P2-8 | Front/rear registration offset | §5.6 | Measure CIS separation in lines per dpi | SSOT entry if registration supported |
| P2-9 | ZLP question | Appendix B | VERIFICATION_REPORT vs SSOT contradiction | Capture evidence; SSOT is authority until disproven live |

---

## 7. Test and CI plan

### 7.1 Existing inventory [FACT]

Nine tests, all happy-path: `sidecar/tests/test_pipeline.py` (7: crop, deskew 4°, docG whitening, docC stamp, photo, profile resolve, bin2pdf simplex-gray + duplex-color uniform blocks) and `test_server.py` (2: auth 401/200 + async PDF + reprocess happy path; TTL purge). Synthetic blocks are uniform fill (`0xDC`/`0xB4`) — any de-interleave passes; fill covers the full block including the "status" segment, implicitly endorsing Section 2.4. Misses: decoder geometry/channel/mirror/tail segment, 5 of 7 modes, short/partial/misaligned raw, meta conflicts, driver entirely (un-importable: signal handlers + atexit + libusb load at import, `d600_driver.py:226-228,567-574`), sequence validity, PDF DPI/MediaBox, reprocess failures, queue/restart/collision, pipeline memory, CLI validation. Upload test polls ≤2 s for PDF (timing-sensitive).

### 7.2 Pattern-based decoder tests [PROPOSAL]

Synthetic blocks where every byte encodes its origin; assert exact pixels:

- **Duplex color:** h0 pixel x = `(x&0xFF, 0xA0|(line&0xF), 0x50)`, h1 = `(0xC0|(line&0xF), x&0xFF, 0x60)` style distinct per-channel/per-line values → assert Front=[h0.R,h1.G,h0.B], Rear=[h1.R,h0.G,h1.B], lines 0–7, ≥3 blocks (catches block-boundary misalignment). Unique ramp in bytes `pix_len..blk_len-1` asserting where it lands — documents Section 2.4 convention in executable form.
- **Gray duplex:** front line-ramp, rear inverted ramp; split offsets at 300 and 600.
- **Mirror:** asymmetric x-ramp through both `d600_image.main` and `sidecar.decoder.decode_raw_bin`, including `side="front"/"back"` extraction.
- **All-7-modes table test:** parametrized block size/width/height from one shared mode table. **[PROPOSAL]** extract geometry into one module imported by driver, decoder, sidecar — constants currently duplicated in `d600_driver.py:641-739`, `d600_image.py:27-40`, `sidecar/decoder.py:20-28` with no consistency check.
- **Negatives:** 0 bytes, 1 byte, block−1, block+partial → typed error; meta conflict matrix; simplex-600-gray rejection; unknown mode_id; invalid side.
- **PDF:** parse MediaBox; inches = px/dpi per page; mixed 300+600 pages.

### 7.3 Host-side state-machine tests [PROPOSAL]

- **EOP state machine (Section 3.6)** as pure function: synthetic EP event + block-stat streams — premature EP rejected, true EP + optical agree, EP silent, black media fallback, repeated spurious, short page, max_blocks flagged.
- **Optical detector:** synthetic blocks — dark band mid-page, black page, short card, glossy (bright tail, dark mean), duplex one-side-dark; threshold sensitivity sweep documented, not tuned offline.
- **Driver block loop:** requires refactor — extract loop/EOP behind transport interface (fake `bulk_in_exact`/`poll_interrupt_watch`/`ctrl_out`) since importing `d600_driver` has side effects. Then trailing boundary (event at block k → exactly N blocks, last index k+N−1, per mode; event at block 9; byte `0x24`; error-completion restart), short chunk, watch error, max_blocks status, sequence validator vs shipped JSONs + mutations.
- **Firmware logic:** fake-USB transfer lifetime/concurrency, ring wrap/abort/reset-while-active, uploader fault matrix, snapshot concurrency, config/NVS corruption, eject arithmetic, geometry static asserts. Firmware compile remains GitHub Actions (ESP-IDF v5.4.4, esp32s3).

### 7.4 Python CI workflow outline [PROPOSAL]

New `.github/workflows/python.yml`:

- **Triggers:** push/PR paths `driver/**`, `sidecar/**`, `requirements*.txt`, the workflow itself; `workflow_dispatch`. Firmware workflow stays separate; `permissions: contents: read` by default, write only on tag-release job.
- **Test job:** matrix Python 3.11/3.12/3.13 (declare floor — code needs ≥3.9 for `asyncio.to_thread`; pick and document 3.11+), ubuntu-latest: install sidecar + root requirements, `pytest sidecar/tests driver/tests -q`, sequence validator (P0-4), compileall/import smoke for `d600_image` + sidecar (not `d600_driver` until import-safe).
- **Lint job:** ruff check + format-check (no linter config exists today).
- **Pinning:** actions by full SHA (or consciously keep major tags); pin `esptool` in firmware workflow; Python deps upper bounds or lock/constraints (`pip-tools`/`uv lock`) — today `>=` only, pytest+httpx shipped in runtime requirements (split `requirements-dev.txt`), root vs sidecar numpy floors differ (1.24 vs 1.26) — unify.

---

## 8. Handoff execution protocol (Antigravity + Hydrogen, on site)

### 8.1 Ordered checklist

Work top-down, **one active step at a time**. Do not start a step until the previous step's report (8.2) is written. Offline steps (P0/P1 code + host tests) may be interleaved with on-site experiments only if the Conductor track says so; otherwise finish the active track step first.

1. **Baseline capture (on site, no code change).** Record: firmware git SHA, descriptor dump (speed, EP 0x83 MPS/`bInterval`, config descriptor), HS PC baseline EP block for 20 cm receipt simplex-300-color (≥5 runs), ESP32 current-behaviour EP/optical blocks same sheet/mode (≥5 runs). Archive raw `.bin` + logs with run IDs.
2. **Status-trailer fact (P2-4).** Right-edge detail target scan or archived-raw analysis per Section 2.4. Report verdict with evidence; propose SSOT §2/§8 wording. No decoder change either way until verdict is recorded.
3. **EOP experiments in order:** (a) PC FS hub → (b) continuous-watch diagnostic → (c) no-clear A/B → (d) lamp/arming idle → (e) num_bytes → (f) cadence. Skip an experiment only if an earlier decision rule already isolates the mechanism; record the skip reason. EP observe-only in all diagnostic builds; passthrough eject; universal stop conditions (3.3).
4. **EOP decision + state machine.** Based on 3, either adopt Section 3.6 machine (host tests first, observe-only live, then active) or document why optical-only remains correct. Update SSOT/conductor track with live evidence only.
5. **P0 offline fixes** in backlog order, each with its proving test, each as its own commit/PR-sized step. Python CI (7.4) lands with or before P0-4 validator so it gates immediately.
6. **P1 fixes** in backlog order. Windows items only with the Windows machine + scanner present.
7. **Optical/eject calibration (P2-3, P2-6)** with media matrix; thresholds change only with logged tail stats across the matrix, never from a single sheet.
8. **Docs truth-up:** SSOT endpoint-size contradiction, trailing table incl. simplex-600 52, ESP32_ARCHITECTURE EOP/eject currency, CODE_AUDIT historical marking (Appendix B). English only.

### 8.2 Report back after each step — exact artifacts

- Step ID and hypothesis/finding addressed; git SHA of code under test; build source (GitHub Actions run for firmware).
- For experiments: run table (cell, repetitions, first EP block/phase per run, optical dark block, image length), JSONL logs per Section 3.5 schema, descriptor dump, media/mode, cold/warm state, decision-rule outcome stated explicitly (confirmed / rejected / inconclusive + why).
- For fixes: diff summary, tests added and their results, CI run link, live verification run if applicable (media, mode, result image length, EOP source), rollback commit.
- Any new constant entering code/SSOT must cite its live measurement run ID. No run ID, no constant.
- Negative results are reports too. "No premature event in 20 runs" with logs is evidence; silence is not.

### 8.3 Stop conditions and rollback

- Stop any experiment on Section 3.3 universal conditions; safe-stop; do not pull paper against energized rollers; power down if jammed.
- Diagnostic firmware is observe-only for EP and must retain optical/`max_blocks` stop and passthrough eject; if a diagnostic build misbehaves, reflash last production build via OTA/web UI before further experiments.
- Each fix step is independently revertible (own commit); if a P0/P1 fix changes live scan behaviour unexpectedly, revert first, diagnose second.
- Never enable reverse eject as part of EOP diagnostics. Reverse eject returns only after EOP margin + pinch-roller grip are separately verified live.
- No mid-scan `READ_EXT(0x21)`/`write_indirect(0x41)` except an explicitly sacrificial test whose image corruption is accepted in advance and labelled in the log.

### 8.4 Updating SSOT and Conductor tracks

- SSOT changes cite evidence: commit, run ID, media/mode, maintainer-observed result. Mark `[VERIFIED LIVE: <run/artifact>]` only then; otherwise `[HYPOTHESIS]` with the experiment that will settle it.
- Resolve contradictions explicitly (EP size 1 B vs 8 B; status trailer; ZLP) — do not leave both readings standing without an "unresolved" flag and owner.
- Conductor: one active track step; spec records hypothesis + decision rule **before** the experiment, plan checkboxes updated after, negative results recorded in the track, not deleted.
- Documentation in English. Code comments citing this audit should reference section numbers, not copy paragraphs.

---

## 9. Open questions only hardware can answer

1. Actual EP `0x83` descriptor MPS and `bInterval` at Full-Speed and High-Speed; does the device return 1 byte, 8 bytes, or variable length?
2. Does EP `0x20` fire on both insertion and removal, combined as `0x24` with button, and after endpoint clear with no physical transition?
3. Under continuous watch, when exactly does first `0x20` occur relative to bite, pre-stream lamp writes, block 1, optical paper entry/exit?
4. Does omitting `endpoint_clear` change re-reporting, data-toggle behaviour, or stall recovery?
5. Which arming/lamp register bit powers the entry sensor; do CIS lamp/PWM states induce B21/EP pulses at idle?
6. Are B21 16 ms pulses present under PC FS/HS idle polling, or only ESP32 control cadence?
7. Does PC Full-Speed through a USB 1.1 hub reproduce premature EP with the existing driver?
8. True entry-sensor-to-front/rear-CIS distance in blocks per mode; does EP+trailing stop before or after pinch-roller grip is lost?
9. Why does `MOTOR_BUSY` clear early on ESP32 — device state perturbation, polling cadence, control-transfer side effect, or sampled sub-state?
10. Is the `st_len` segment pixel tail or status (Section 2.4)?
11. Normal pre-stream duration per mode vs uploader first-byte deadline; status short-read frequency/framing in the wild.
12. Duplex line layout confirmation for per-side optical statistics; front/rear registration offset in lines.
13. For black media, can EP fallback be made reliable, or is post-stream level confirmation required?
14. Does `usbscan.sys` allow single-read `blk_len`, or are two reads truly required (SSOT §8)?
15. Which vendor-sequence ctrl_in reads are expected-fail sync reads vs must-succeed?

---

## Appendix A — Security findings (accepted risk, brief)

Owner decision: home scanner, trusted LAN, security hardening deprioritized. Recorded for completeness; **do not expose to the internet** without revisiting. No ranking, no plan dependency.

- ESP32 Web API unauthenticated incl. OTA/config/scan/stop/last_scan/logs (`web_server.c:652-685`); published default SoftAP password; short AP password silently yields open AP (`app_config.c:~128-130`, `wifi_mgr.c:45-52`). Fallback AP + unauthenticated OTA is the sharpest edge if the AP is ever reachable by others.
- TLS verification disabled in `sdkconfig.defaults:28-29` (`ESP_TLS_INSECURE`, `SKIP_SERVER_CERT_VERIFY`) despite CA-bundle/mTLS code in `uploader.c:47-59` — "standard HTTPS" in UI may not verify; relevant only if upload leaves the LAN.
- Sidecar path traversal via `X-D600-Mode-Id` embedded in job_id → bin/meta/PDF paths (`server.py:~161-167,91-99`). One-line validation fix (digits 0–6) also improves job-ID correctness; worth doing as correctness, not security theatre.
- Sidecar auth optional, off by default, non-constant-time compare; binds `0.0.0.0:8080`; no upload/queue/rate limits (disk-fill from LAN client); raw retention edges in Section 5.10.
- Secrets plaintext in NVS (Wi-Fi/AP passwords, auth token, mTLS key), no flash/NVS encryption or secure boot (`app_config.c:173-235`); auth token permitted over plain HTTP; full upload URL logged, logs unauthenticated (`uploader.c:47,140-150`).

## Appendix B — Documentation drift

- SSOT §2 EP 0x81 "29,696 B per block" vs §8 total 29,760; §8 pixel/status split vs Section 2.4; EP 0x83 8 B vs 1 B (Section 2.2); §7.2 trailing without full per-mode table; simplex-600 trailing 52 only in code.
- `docs/ESP32_ARCHITECTURE.md` still describes EP EOP and return-eject as current; production is optical EOP + passthrough.
- `docs/CODE_AUDIT.md` audits a deleted C driver, claims Bulk OUT ZLP *required* (BUG #5) contradicting SSOT §6 "CRITICAL — NO ZLP … corrupts shading", references nonexistent `host_test/`. Mark historical or delete; as-is it is a trap. ZLP truth needs capture evidence (P2-9); SSOT is authority until disproven live.
- Driver module docstring stale (simplex-only framing, watchdog `0x02=0x18` vs code `0x02=0x00`, `d600_driver.py:1-16,547,556-561`); `panic_stop` always `0x01=0xA2` even after duplex, undocumented.
- `d600_image.py` docstring omits duplex-600 modes; partially unused size constants; `is_rear` ignored (Section 5.9). README omits sidecar. Root vs sidecar requirements diverge (numpy floors; pytest in runtime requirements).

## Appendix C — Checked, no finding

Shell/subprocess injection, SSRF from request, zip-slip: none found. Secrets in code: none beyond Appendix A AP default. `write_indirect(0x41)` during streaming: absent at HEAD. Bulk chunk cap 16,384 B: respected. Ring SPSC core arithmetic: correct. Config `to_json`: secrets not returned, only `*_set` flags. Decoder pure-Python fallback splits match numpy path by inspection. Trailing table physical coherence: verified arithmetically (Section 2.3).

---

*End of audit. Next action: Section 8.1 step 1 (baseline capture) on site, or P0-1/P0-4 offline if hardware time is unavailable — one active step, reported per Section 8.2.*
