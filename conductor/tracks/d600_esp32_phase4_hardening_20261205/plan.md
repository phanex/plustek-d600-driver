# Implementation Plan: ESP32-S3 Phase 4 Hardening & Documentation Truth-Up

> **Canonical Hardware Specification:** [docs/HARDWARE_SSOT.md](../../../docs/HARDWARE_SSOT.md)
> **Specification:** [spec.md](./spec.md)
> **Findings Register:** [spec.md §2](./spec.md#2-findings-register)

---

## Phase 0: Baseline Evidence

*Goal: replace "it should build" with a recorded CI result for the Phase 4 tree before any behaviour changes, so a later regression is attributable.*

- [ ] Task 0.1: Get a recorded CI result for the Phase 4 tree **without** making CI build on every push.
  - Maintainer decision (2026-12-05): a build must run only when explicitly wanted. Change `.github/workflows/build-esp32.yml` triggers first, in the same commit: `on: workflow_dispatch` + `push: tags: ["v*"]`, and drop the `branches` / `pull_request` path filters.
  - Consequence: nothing compiles automatically any more; the Phase 4 snapshot is compiled by pressing *Run workflow* against `track/phase4-hardening` (the branch must be pushed first, which no longer triggers a build).
  - Note: `workflow_dispatch` only appears once the workflow file exists on the default branch with that trigger, so the trigger change lands before it is used.
  - Commit message: `ci: make firmware build manual/tag-only; snapshot phase 4 for first compile`
  - No source edits to `firmware/esp32/main/` in this commit; the point is to fail or pass honestly.
  - Expectation: this is the **first time** the Phase 4 sources are compiled by ESP-IDF at all — `status_led.c.obj` is absent from the local build tree and `.ninja_log` has no `status_led` entry, so a first-attempt failure is a normal outcome, not a regression.
- [x] Task 0.2: Record the run id, target, and compiler warnings in this plan (`[CI: <run-id> OK|FAIL]`) and fix any compile error before Task 1.1.
  - `[CI: 51668103819 OK]` (`exp/fs-bufferfull-pre-scan-regs` @ `f4f025e`, target `esp32s3`, ESP-IDF `v5.4.4`, 2m50s) — built cleanly and OTA-flashed to `ota_1` (`http://192.168.0.134`). Also fixed silent `/api/ota` 404 caused by `cfg.max_uri_handlers=14` with 15 URIs (`4c04b62` -> `18`, hardened in `f4f025e` with `/api/ota` at index `0` + `_Static_assert` + registration error logging).
  - `[CI: 51682677272 OK]` (`exp/fs-bufferfull-pre-scan-regs` @ `526701e`, 2m27s, `ota_0`) — permanent `mode=0` `BUFSEL=0x0F`, `7 MB` PSRAM ring buffer (`1,043 KB` free PSRAM), debug hooks (`/api/dbg_ctrl`, `/api/logs`, `s_log_ring`) removed, verified live on real receipt.
  - Known risk areas to watch in the log: `driver/gpio.h` and `driver/rmt_tx.h` availability with the current `REQUIRES` list (`main/CMakeLists.txt`), `CONFIG_D600_LED_*` symbols being undefined until `Kconfig.projbuild` is registered, and `gpio_config()` return-value warnings.
- [ ] Task 0.5: Tracked loose ends carried from 2026-12-24/25 sessions:
  - Merge `exp/fs-bufferfull-pre-scan-regs` into `master` (currently `master` is at `2e961f4`) after Web UI track finishes.
  - Review and close (or cherry-pick valid doc notes from) open PR #1 (`audit/eop-correctness-2026-12-17`).
  - Back off / silence the 20 s `esp-tls select() timeout` health-probe log spam when `upload_url` points to an unreachable server (restore/verify `upload_url` when the Docker sidecar is deployed).
  - Verify and clarify `st_len` semantics in `docs/HARDWARE_SSOT.md` (line 8 pixel tail vs status trailer).
- [ ] Task 0.3: Confirm shipping posture for accepted-risk F-12 and record the answer in spec.md §2 (factory defaults vs. operator-enabled `outbound_only`).
- [ ] Task 0.4: Phase Verification & Checkpoint (Refer to workflow.md) `[checkpoint: ]`

---

## Phase 1: Host Test Harness (Test-First Infrastructure)

*Goal: make the workflow.md TDD requirement executable. ESP-IDF does not run on this workstation and the tracked build policy is GitHub Actions, so the harness must build and run on the `ubuntu-latest` runner with plain `CMake` + `gcc`, with zero IDF dependency.*

- [ ] Task 1.1: Write a failing CI job spec: add a `host-tests` job to `.github/workflows/build-esp32.yml` that configures `firmware/esp32/tests/` and runs `ctest --output-on-failure`.
  - Constraint (Task 0.1): the workflow is manual/tag-only, so this job runs on the same explicit trigger. That is acceptable — a compile gate that runs on demand is the maintainer's stated preference, and host tests are cheap to re-run locally with `cmake` + `ctest`.
  - Acceptance: the job appears in the Actions UI and fails because no test project exists yet.
- [ ] Task 1.2: Create `firmware/esp32/tests/` as a standalone CMake project (`CMakeLists.txt`, `main.c`, `assert_util.h`) with a minimal assertion harness (no external framework, no network fetch).
- [ ] Task 1.3: Add a `firmware/esp32/main/pure/` directory for IDF-free logic and document the rule in `docs/ESP32_ARCHITECTURE.md`: *files under `pure/` may not include `esp_*` or `freertos/*` headers.*
- [ ] Task 1.4: Add a compile-time/lint guard task: a script that greps `pure/` for forbidden includes and fails the host-tests job.
- [ ] Task 1.5: Phase Verification & Checkpoint (Refer to workflow.md) `[checkpoint: ]`

---

## Phase 2: Pure-Logic Extraction & Failing Tests (Red)

*Goal: turn the behaviours that broke in Phase 4 into testable functions before touching firmware.*

- [ ] Task 2.1: Write failing tests for the **config JSON → struct mapping** and clamps (`clamp_u16`, `clamp_btn_window`, `idle_remind_min` 0…1440, `admin_timeout_min` 1…120, `outbound_only` bool).
- [ ] Task 2.2: Extract that mapping from `app_config.c` into `pure/cfg_json.c` behind an NVS-free API (`int cfg_json_apply(app_config_view_t *, const char *json, size_t len)`), keeping `app_config.c` as the NVS adapter. Re-run tests → green.
- [ ] Task 2.3: Write failing tests for **side/dpi/color → `gl843_scan_mode_t` resolution** (`app_config_resolve_hw_mode`), covering all 12 combinations including back-only and 600 DPI gray.
- [ ] Task 2.4: Extract `app_config_resolve_hw_mode` into `pure/mode_map.c`; re-run tests → green.
- [ ] Task 2.5: Write failing tests for the **button gesture state machine** (F-06): single/double/triple detection, window boundaries, press shorter than the debounce period, held 3 s, held 10 s, bounce bursts.
- [ ] Task 2.6: Extract the click detector out of `main.c:751-775` into `pure/gesture.c` (`gesture_feed(&st, bool pressed, int64_t now_us) -> gesture_t`); re-run tests → green.
- [ ] Task 2.7: Write failing tests for **ring buffer semantics** (F-13): wrap-around, zero-length read is EOF not error, abort unblocks both sides, `ring_stream_write` timeout leaves data intact.
- [ ] Task 2.8: Introduce `ring_stream_port.h` with an IDF implementation and a host implementation (pthread/semaphore shim) so `ring_stream.c` compiles twice; re-run tests → green.
- [ ] Task 2.9: Phase Verification & Checkpoint (Refer to workflow.md) `[checkpoint: ]`

---

## Phase 3: Firmware Fixes (Green)

*Goal: close S1/S2/S3 findings. Every task must state its evidence: a passing host test, a CI run, or a hardware note.*

- [ ] Task 3.1 (**F-01, F-02**): Remove network I/O from `supervisor_task`.
  - `supervisor_task` (4096 B) only sets a request flag; the work moves to `uploader_task` (8192 B, `uploader.c:224`), whose blocking wait becomes `xQueueReceive(s_req_q, &req, pdMS_TO_TICKS(1000))` so it can service probes without a scan.
  - `uploader_request_health_probe()` replaces the direct `uploader_probe_health()` call at `main.c:572`; supervisor reads `uploader_is_server_ok()` from cache only and must never block longer than one poll period.
  - Test: `pure/health_policy.c` (`health_should_probe(now_us, last_us, busy, sta_ok)`) covering the 20 s cadence, the busy suppression and the "no URL configured" case.
- [ ] Task 3.2 (**F-03**): Restructure `run_upload()` to a single exit path (goto cleanup or an inner function) so `s_uploading = false` runs on every return, including the OOM branch (`uploader.c:90-96`) and the no-URL branch (`uploader.c:99-108`).
  - Test: a host-side wrapper over a stubbed ring/HTTP port asserting `uploader_is_busy() == false` after each early-exit path.
- [ ] Task 3.3 (**F-04**): Make the `BOOT` short press a true toggle: `if (web_server_is_running() && s_admin_ondemand) stop; else start;` — drop the `cfg->outbound_only` condition from the toggle and from the inactivity auto-shutoff (`main.c:551`); keep `outbound_only` only for the boot-time `start_web` decision (`main.c:640-652`).
  - Test: `pure/admin_policy.c` (`admin_next_action(running, ondemand)`) plus the timeout predicate, covering `outbound_only` true and false.
- [ ] Task 3.4 (**F-05**): Add `wifi_mgr_exit_admin()` that disables the SoftAP when the station is connected (`disable_ap()` refactored to be callable from outside the event handler), and call it from both the toggle-off path and the admin timeout path (`main.c:551-559`). Keep the AP up when the station is down — that is the only way back in.
  - Note: `disable_ap()` currently only acts when `esp_wifi_get_mode() == WIFI_MODE_APSTA` (`wifi_mgr.c:70-79`); confirm the same guard is correct for the admin-exit path or add an explicit mode set.
- [ ] Task 3.5 (**F-06**): Drive `pure/gesture.c` from the supervisor with a 20 ms sampling period and a ≥ 50 ms debounce; feed both `GPIO0` and scanner `Bank 0x21`/`EP 0x83` events so the same detector serves both buttons.
- [ ] Task 3.6 (**F-07**): Replace the bare `volatile int64_t` with `activity_mark()` / `activity_last()` accessors guarded by a `portMUX` critical section (or `_Atomic uint64_t` where ESP-IDF allows it); cover `s_last_activity_us`, `s_last_http_us`, `s_flash_until_us`.
- [ ] Task 3.7 (**F-11**): Remove `CONFIG_ESP_TLS_INSECURE` / `CONFIG_ESP_TLS_SKIP_SERVER_CERT_VERIFY` from `sdkconfig.defaults` and set `skip_cert_common_name_check` only when the user selected "skip verify" (`uploader.c:45-47` already sets CN check; also set `hcfg.skip_cert_common_name_check`-equivalent for full skip).
- [ ] Task 3.8: CI build + host tests green; record run id and the change in `ESP32_ARCHITECTURE.md` behaviour table.
- [ ] Task 3.9: Phase Verification & Checkpoint (Refer to workflow.md) `[checkpoint: ]`

---

## Phase 4: Documentation Truth-Up (F-08, F-09, F-10)

*Goal: make every provenance badge resolvable by a third party, per the SSOT's own "Zero Invented Constants" rule.*

- [x] Task 4.1: Add a **Provenance & Archive Locations** section to `docs/HARDWARE_SSOT.md` listing, for each primary reference (`Scanapi.ini`, `api-snowman.md`, `api-ghidra.md`, `scan_full.pcapng`, `bite_sniff_5x.pcapng`, `decompile/`), the exact artifact name and where it is archived (OptiPlex analysis workstation, external archive), stating explicitly that these artifacts are not in the public repository. Also added to `AGENTS.md` as an *External analysis artifacts* section.
  - Delivered as SSOT §0. Exact per-artifact SHA-256 fingerprints are deferred: the artifacts are not reachable from this workstation, and a fabricated hash would be worse than none.
- [x] Task 4.2: Rewrite every dead path in `docs/HARDWARE_SSOT.md`. 21 distinct `host_test/...` references, sorted into three buckets:
  - **Renamed** → `driver/`: `d600_driver.py`, `d600_image.py`, `motor_bite_real.bin`, `exact_*_sequence.json`, `standalone_*` outputs.
  - **Archive-only** (deleted in `5b698d6`, never re-added): `step2_test_button.py`, `test_stream_block1.py`, `docuaction_*.pcapng` — now marked `(archive)` in the badge.
  - **Removed** the absolute `file:///c:/...` link; it is now a normal relative Markdown link to the motor curve file in `driver/`. Also de-pathed `docs/Scanapi.ini` → `Scanapi.ini` (11 occurrences) since the file has no repository path at all.
- [x] Task 4.3: Verify every path reference in `docs/HARDWARE_SSOT.md` resolves after the Task 4.2 rewrite. Done once, by hand, with a throwaway script — **no checker is committed**, because a permanent gate was not requested and a new CI workflow would build on every `.md` push.
  - Result: 0 dangling references in the shipped documentation. The only unresolved names are the archive-only artifacts that §0 now declares explicitly.
- [x] Task 4.4: Update `AGENTS.md`: `host_test/` → `driver/`, build policy (*firmware is built in GitHub Actions only; no local ESP-IDF/Python/WSL installed or required*), analysis policy (*protocol extraction is closed, completed on the OptiPlex workstation*), corrected Phase 3 mode list, Phase 4 status set to *implemented, not yet compiled or run*, and a pointer to this track.
- [ ] Task 4.5: Document the Phase 4 surface in `README.md` and `docs/ESP32_ARCHITECTURE.md`.
  - **Deferred deliberately.** An earlier draft in this session wrote the full LED/gesture/NVS tables, but the behaviour has never been compiled or run, so documenting it would manufacture a second source of truth that contradicts reality. This task unblocks only after Task 5.2 records hardware evidence.
  - Spec of what must be documented is preserved in `spec.md` §2 (F-01…F-07) and in the Phase 4 block of `esp32_s3_usb_host_firmware_20261203/plan.md`.
- [x] Task 4.6 (**F-09**): Reconcile `conductor/tracks/esp32_s3_usb_host_firmware_20261203/plan.md`: re-open Phase 4 tasks as `[~]` until Phase 3 of this track supplies CI + hardware evidence, attach `[CI: <run-id>]` to each, and add `Phase 4 hardening → ../d600_esp32_phase4_hardening_20261205/`.
  - **Done.** All three Phase 4 tasks are `[~]` with a status block explaining the missing evidence (no `status_led.c.obj`, no `.ninja_log` entry, last green run predates the code), a cross-link to this track, and the specific findings each task still has to clear.
- [x] Task 4.7: Update `conductor/tracks.md` markers for the ESP32 track from `[ ]` to `[~]` (in progress, hardening).
  - **Done.** Both entries now carry a `*Status:*` line: the ESP32 track records "Phases 1–3 verified live; Phase 4 implemented but never compiled or run", and this track is marked `[~]` in progress.
- [ ] Task 4.8: Phase Verification & Checkpoint (Refer to workflow.md) `[checkpoint: ]`

---

## Phase 5: Hardware Verification & Release

*Goal: the only claims allowed to be `[x]` are the ones with a CI run id plus a human-observed hardware note from the maintainer.*

- [ ] Task 5.1: Flashing recipe recorded: `d600_esp32.bin` via `POST /api/ota` or `d600_esp32_merged.bin` at `0x0` (CI artifact from Phase 3).
- [ ] Task 5.2: Manual verification matrix (maintainer, on hardware) — record pass/fail per row in this plan:
  - LED: READY, BUSY, ADMIN_AP, ERROR (USB unplugged), IDLE_REMIND (`idle_remind_min = 1` for the test).
  - `BOOT` short press: admin UI on → off; SoftAP appears → disappears with station connected.
  - `BOOT` 3 s hold: admin UI + SoftAP forced on.
  - `BOOT` 10 s hold: NVS factory reset + reboot (settings back to defaults).
  - `outbound_only = true`: no HTTP server after boot; `BOOT` short press brings it back.
  - Health probe: pull the server URL, wait ≤ 20 s, LED goes ERROR, device keeps scanning.
  - Regression: one 300 DPI Color simplex scan and one 300 DPI Duplex scan complete with `HTTP 200` and correct decoded images.
- [ ] Task 5.3: Tag and release: bump `version.txt`/`esp_app_desc` version, `git tag vX.Y.Z`, confirm the release workflow publishes `d600_esp32.bin` + merged image.
- [ ] Task 5.4: Close this track and mark Phase 4 of `esp32_s3_usb_host_firmware_20261203` complete with the CI run id and Task 5.2 evidence.
- [ ] Task 5.5: Phase Verification & Checkpoint (Refer to workflow.md) `[checkpoint: ]`

---

## Findings → Task Map

| ID | Severity | Finding | Tasks |
|---|---|---|---|
| F-01 | S1 | Health probe on 4096 B supervisor stack | 3.1 |
| F-02 | S1 | Probe blocks supervisor up to 8 s | 3.1, 2.5 |
| F-03 | S2 | `s_uploading` leaks on early returns | 3.2 |
| F-04 | S2 | Asymmetric `BOOT` toggle | 3.3 |
| F-05 | S2 | SoftAP never torn down after admin mode | 3.4 |
| F-06 | S3 | No debounce, 250 ms poll for 50 ms threshold | 2.5, 3.5 |
| F-07 | S3 | Non-atomic 64-bit timestamps | 3.6 |
| F-08 | S4 | SSOT cites deleted files | 4.1–4.4 |
| F-09 | S4 | Plan/registry status vs evidence | 0.1–0.2, 4.6, 4.7, 5.4 |
| F-10 | S4 | No automated tests | Phase 1, 2 |
| F-11 | S3 | Global TLS skip-verify defaults | 3.7 |
| F-12 | — | Unauthenticated REST API (accepted, admin-mode only) | 0.3 (record only) |
| F-13 | S3 | Ring buffer edge cases untested | 2.7, 2.8 |
| F-14 | S4 | CI builds on every firmware edit | 0.1 |
