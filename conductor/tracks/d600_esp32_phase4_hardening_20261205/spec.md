# Specification: ESP32-S3 Phase 4 Hardening & Documentation Truth-Up

> **Single Source of Truth (SSOT):** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)
> **Reviewed Track:** [esp32_s3_usb_host_firmware_20261203](../../tracks/esp32_s3_usb_host_firmware_20261203/index.md)
> **Review Date:** 2026-12-05

---

## 1. Context & Trigger

Track `esp32_s3_usb_host_firmware_20261203` marks Phase 4 (status LED, ESP32 `BOOT` button, outbound-only / on-demand admin mode) as `[x]`, but the Phase 4 implementation was written **after** the last successful cloud build:

| Evidence | Value |
|---|---|
| Last green CI run | `47425395782` (2026-12-04 21:07Z) for commit `2ddb7d6` |
| Local build artifact | `firmware/esp32/build/d600_esp32.bin`, 2026-12-04 21:48 |
| Phase 4 source files | last modified 2026-12-04 23:26–23:28 |
| Build tree proof | `firmware/esp32/build/esp-idf/main/CMakeFiles/__idf_main.dir/` contains `app_config.c.obj`, `main.c.obj`, `uploader.c.obj`, `web_server.c.obj`, `wifi_mgr.c.obj` — and **no `status_led.c.obj`**. `.ninja_log` contains no `status_led`, `Kconfig.projbuild`, `p4_cfg` or `idle_remind` symbols. |
| Git state | `status_led.{c,h}` and `Kconfig.projbuild` untracked; 10 files modified, uncommitted |

Consequently the Phase 4 code has never been compiled by ESP-IDF (v5.4.4) and has never run on hardware. This track records the 2026-12-05 code review of that work, corrects documentation/provenance defects that block auditable traceability, and schedules the firmware fixes with tests.

**Scope note:** no firmware behaviour is changed by this track's documentation phase; code changes are sequenced and test-gated in [plan.md](./plan.md).

---

## 2. Findings Register

Severity: **S1** = crash / data corruption, **S2** = functional defect, **S3** = robustness / maintenance, **S4** = documentation.

### S1 — Supervisor stack exhaustion on the periodic health probe (F-01)
`main.c:570-573` calls `uploader_probe_health()` from `supervisor_task`, which is created with a **4096 B** stack (`main.c:659`). That call reaches `uploader_test_connection()` → `esp_http_client_perform()` with mbedTLS (`uploader.c:263-277`). The dedicated uploader task needs **8192 B** for the same call (`uploader.c:224`). The probe fires 20 s after boot (`main.c:570`) and every 20 s thereafter whenever the station is connected and idle — an almost certain first-probe stack overflow / watchdog reboot.

### S1 — Health probe blocks the supervisor for up to 8 s (F-02)
`uploader_test_connection()` sets `hcfg.timeout_ms = 8000` (`uploader.c:265`). The supervisor loop is a 250 ms cadence (`main.c:605`) that also owns the `BOOT` button state machine. During a probe the 10 s factory-reset hold (`main.c:515-521`) and the 3 s admin-mode hold (`main.c:526-530`) are observed late or not at all; an unresponsive probe can make a 10 s hold register as a press-and-release.

### S2 — `s_uploading` leaks on two early returns (F-03)
`s_uploading` is set at `uploader.c:84` and cleared at `uploader.c:154` and `uploader.c:206`. The allocation-failure branch (`uploader.c:90-96`) and the "no upload URL configured" branch (`uploader.c:99-108`) return without clearing it, so `uploader_probe_health()` (`uploader.c:301`) returns immediately forever and server health never recovers for the rest of the boot.

### S2 — `BOOT` short-press toggle is asymmetric (F-04)
`main.c:531-541`: the "stop admin UI" branch requires `web_server_is_running() && cfg->outbound_only && s_admin_ondemand`. With the intended shipping configuration (`outbound_only = true`) the toggle works as designed. The defect is confined to the factory default `outbound_only = false` (`app_config.c:137`): every short press then falls through to the "start" branch, so the admin UI cannot be dismissed by button, and the inactivity auto-shutoff at `main.c:551` never applies either because it is also gated on `cfg->outbound_only`. A button whose second press is a no-op is a usability trap regardless of which default ships, so the fix removes the `outbound_only` gate from the toggle itself and keeps it only for the boot-time decision.

### S2 — SoftAP is never torn down from admin mode (F-05)
`wifi_mgr_force_ap()` (`wifi_mgr.c:244-252`) enables the AP through `enable_ap_if_needed()`. The only disable path is `disable_ap()` on `IP_EVENT_STA_GOT_IP` (`wifi_mgr.c:121`). Leaving on-demand admin mode therefore leaves `D600-Scanner` broadcasting until the next station reconnect or reboot.

### S3 — Button sampling has no debounce and a coarse poll (F-06)
The supervisor polls `GPIO0` every 250 ms (`main.c:605`) while treating any hold ≥ 50 ms as a short press (`main.c:531`); there is no debounce window and no sample counter. The scanner-button path has a 70 ms inter-click guard (`main.c:758`) but that is a de-bounce of *gesture counting*, not of contact bounce: it runs on the same 250 ms loop, so a genuine 30 ms tap is invisible while a bouncing edge sampled twice inside 70 ms is silently swallowed. Sub-250 ms taps are dropped, and the 3 s / 10 s thresholds share a single edge detector with no hysteresis.

### S3 — Unsynchronised 64-bit timestamps (F-07)
`s_last_activity_us` (`main.c:70`) and `s_last_http_us` (`web_server.c:30`) are `volatile int64_t` written from several tasks and read from the supervisor. On the 32-bit Xtensa core a 64-bit read is not atomic, so `idle_remind_min` (`main.c:577-585`) can fire immediately after boot or never. `status_led.c:24` (`s_flash_until_us`) has the same shape.

### S3 — TLS defaults contradict the configured default (F-11)

`firmware/esp32/sdkconfig.defaults` sets `CONFIG_ESP_TLS_INSECURE=y` and `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY=y` globally, while the application default is "standard CA bundle" (`app_config.c:123`, `uploader.c:44-51`). The global switch silently disables certificate verification even when the user selected CA bundle or custom CA / mTLS.

### S3 — Ring buffer edge cases are untested (F-13)
`ring_stream.c` is the only component on the critical path between USB and HTTP, and it has no test at all. Two known-sharp edges are visible by inspection: `ring_stream_read()` returns `ESP_OK` with `*out_len == 0` for EOF (`ring_stream.c:133-136`), which a consumer must distinguish from "no data yet"; and `ring_stream_reset()` (`ring_stream.c:38-49`) clears `s_head`/`s_tail`/`s_used` and drains both semaphores while `ring_stream_write()` may already be inside its wait loop on `s_space_sem`. Neither behaviour is pinned by a test, and both are trivial to cover with the host harness from Phase 1.

### S4 — Documentation and provenance drift (F-08)
`docs/HARDWARE_SSOT.md` cites files that do not exist in the repository. Two different failure modes, both verified:

1. **Never committed at all** — `git log --all -- <path>` returns zero commits for `docs/Scanapi.ini`, `api-snowman.md`, `api-ghidra.md`, `scan_full.pcapng` and `bite_sniff_5x.pcapng`. They are external analysis artifacts that lived only on the analysis workstation; the SSOT's `[VERIFIED: Scanapi.ini]`, `[VERIFIED: api-snowman.md]` and `[VERIFIED LIVE: scan_full.pcapng]` badges are therefore unresolvable for any reader of the repository.
2. **Deleted from history by `5b698d6`** — `decompile/` (Hex-Rays / Binary Ninja output) and `host_test/` (renamed to `driver/`) were removed in the same commit that introduced the SSOT, so `[VERIFIED LIVE: host_test/step2_test_button.py]`, `host_test/exact_*_sequence.json` and similar badges are now dangling.

`AGENTS.md` still points at `host_test/d600_driver.py` and `host_test/motor_bite_real.bin`, and `docs/HARDWARE_SSOT.md:152` contains an absolute `file:///c:/...` link. This breaks the project's own "Zero Invented Constants" audit rule, because a reviewer cannot resolve a single `[VERIFIED LIVE: <trace>]` badge.

### S4 — Plan and registry disagree with reality (F-09)
`plan.md` Phase 4 tasks are `[x]` with no CI or hardware evidence, while `conductor/tracks.md` still lists the track as `[ ]`. `docs/ESP32_ARCHITECTURE.md`, `README.md` and `AGENTS.md` do not describe the LED / `BOOT` / outbound-only behaviour at all.

Documenting that surface is deliberately deferred, not forgotten: the behaviour has never been compiled or run, so writing it into the architecture document now would create a second source of truth that describes intent rather than fact. It unblocks after hardware evidence exists (plan Task 4.5 / 5.2).

### S4 — CI builds on every firmware edit (F-14)
`.github/workflows/build-esp32.yml` triggers on `push`/`pull_request` filtered to `firmware/esp32/**`, so a comment-only edit to a firmware file starts a full ESP-IDF build. Maintainer decision (2026-12-05): a build must run only when explicitly requested. The workflow becomes `workflow_dispatch` + tag-driven (plan Task 0.1).

### S4 — No automated tests for the firmware (F-10)
`conductor/workflow.md` mandates TDD and >80% coverage. Python host tests did exist (`host_test/test_prescan_sequence.py`, `test_endpoint_recovery.py`, `test_full_scan.py`) and were deleted with the `host_test/` → `driver/` restructure in `5b698d6`, leaving `driver/` with no tests. For the firmware there has never been a test: no test target exists and `.github/workflows/build-esp32.yml` only compiles. Every firmware claim is therefore verified by inspection or by hand on hardware.

### Accepted risk (no change scheduled) — unauthenticated REST API (F-12)
`/api/ota`, `/api/scan` and `/api/config` have no authentication (`web_server.c:639-675`). Product decision taken 2026-12-05: the HTTP server is an **admin-mode-only** interface, and admin mode is entered deliberately (BOOT button / GPIO0 / SoftAP setup), so a LAN peer reaching it is considered out of the threat model. This finding is recorded only; no task is scheduled.

> **Deployment caveat to confirm:** with factory defaults (`outbound_only = false` from `app_config.c:137`, `apps` SSID blank) `web_server_start()` runs at boot (`main.c:640-652`) and the fallback SoftAP `D600-Scanner` / `plustek600` (`app_config.c:119-120`) may broadcast. If devices ship with factory defaults, admin-mode-only framing does not hold until `outbound_only` is enabled by the operator. Confirm intended shipping posture in Task 0.3; no code change is implied by this note.

---

## 3. Functional Requirements

1. **FR-1:** The periodic server health probe must not execute network I/O on the supervisor task, and must not exceed the stack budget of whatever task performs it.
2. **FR-2:** No network operation may delay `BOOT` button gesture recognition by more than one poll period.
3. **FR-3:** `s_uploading` must be false on every exit path of the upload routine.
4. **FR-4:** A `BOOT` short press must toggle admin UI + SoftAP on and off symmetrically, independent of the `outbound_only` setting.
5. **FR-5:** Leaving on-demand admin mode must restore the pre-admin Wi-Fi mode (AP disabled when the station is connected).
6. **FR-6:** Button gestures must be debounced in software with a documented minimum press duration.
7. **FR-7:** Activity timestamps must be read/written atomically on 32-bit targets.
8. **FR-8:** Every `[VERIFIED LIVE: <trace>]` badge in the SSOT must resolve to a named artifact whose location is documented.
9. **FR-9:** Ring buffer edge cases (EOF vs. empty, abort, wrap-around) must be covered by tests.
10. **FR-10:** Hardware-independent logic must have host-executable automated tests that run in CI.
11. **FR-11:** Plan status markers must never claim verification that has no CI/hardware evidence attached.
12. **FR-12:** A firmware build must run only on explicit request (`workflow_dispatch`) or a release tag — never as a side effect of an ordinary commit.

## 4. Non-Functional Requirements

- **NFR-1:** No behavioural change to the verified scan path (`gl843_driver.c`, block streaming, EOP, eject) as part of this track.
- **NFR-2:** All documentation remains in English (AGENTS.md rule 4).
- **NFR-3:** Host tests must build and run in GitHub Actions without ESP-IDF.
- **NFR-4:** Remaining free heap after boot must not regress (the 4 MB ring + 2.5 MB snapshot already occupy ~6.5 MB of 8 MB PSRAM).

## 5. Acceptance Criteria

- [ ] CI build of the Phase 4 tree is green and its run id is recorded in `plan.md`.
- [ ] F-01…F-07, F-11, F-13 are fixed with a test or a hardware evidence note per fix.
- [ ] F-08, F-09, F-10 are fixed; no documentation path points at a nonexistent file, and the host test job runs in CI.
- [ ] A host test target exists and runs in CI, reporting pass/fail for the extracted pure logic.
- [ ] Phase 4 status in `plan.md` reflects evidence only (CI run id + live hardware note).

## 6. Out of Scope

- REST API authentication (accepted risk F-12).
- Any redesign of the GL843 scan sequence, timing or payloads.
- Re-installing ESP-IDF / Python / host tooling on this workstation: firmware builds run in GitHub Actions (verified green as of run `47425395782`), and protocol extraction is closed — it was completed on the OptiPlex analysis workstation, and none of those tools are to be installed here.
