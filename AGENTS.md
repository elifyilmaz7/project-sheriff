# Project SHERIFF — AI Agent Handoff & Engineering Rules

> **Read this file and `docs/AGENT_STATE.md` BEFORE making any edits.**  
> This document keeps all teammates' AI assistants (Claude, Gemini, Codex, Cursor, Antigravity, etc.) synchronized on the real hardware state, verified contracts, and remaining roadmap.

---

## 1. Active Branch & Git Policy

- **Active integration branch:** `integration/final` (on GitHub: `origin/integration/final`).
  - Integrates `main` (`02f4638`) + `origin/hardware/cleanup-and-fixes` (`bd79bcd`) + `origin/control-integration` (`2d5d5d3`) + `origin/fix/ui-ack` (`5dbe576`) with 0 conflicts, plus all Faz 1 & Faz 2 field fixes.
- **Do NOT push directly to `main`** unless the team explicitly approves final merge/PR after full floor demo verification.
- **Raspberry Pi 4 repo location:** `/home/serif/project-sheriff` (branch `integration/final`).
  - Do NOT delete `/home/serif/Desktop/cpp_model_training` on the Pi (kept as backup with extra model variants).
  - Do NOT delete `control/cpp_model_training/best_320_int8_ncnn_model` in the repo (`cpp_vision/run_sheriff.sh` auto-detects it).

---

## 2. Field-Verified Invariants (NEVER BREAK)

Every parameter below has been verified on real SHERIFF + Raspberry Pi 4 + ESP32 hardware. **Do not change or revert any of them without live hardware re-testing:**

1. **Power & Pi 4 Hardware:**
   - Pi 4 powered from SHERIFF XL4015 buck converter set to **5.18 V** via a short (~15–20 cm) cut 3A Type-C cable (**Pink = +5V**, **Black = GND**, D+/D-/CC insulated).
   - Target state: `vcgencmd get_throttled` → **`throttled=0x0`**.
   - 3S 18650 LiPo pack must be charged (`~12.4–12.6 V` full); below `10.2 V` low-battery lockout triggers (`FAULT`).
2. **ESP32 Firmware (`hardware/firmware/sheriff_son/sheriff_son.ino` + `sheriff_hw.h`):**
   - **Unit:** percent-native **`-100.0 .. +100.0 %`** (`MAX_WHEEL_PCT = 100.0f`, `WHEEL_DEADBAND_PCT = 1.0f`, `HW_MIN_PWM = 65`).
   - **Telemetry:** `TELEMETRY_PERIOD_MS = 33` (~30 Hz), **Watchdog:** `WATCHDOG_TIMEOUT_MS = 500` ms.
   - **Verified `SELF_CHECK` response on real ESP32:**  
     `{"self_check":"PASS","mode":"HW_OPEN_LOOP_TOF","unit":"pct","max_wheel":100,"tel_ms":33,"wd_ms":500,"tof_ok":[1,1,1]}`
   - **SHERIFF L298N Motor Wiring (Verified Live):** `vl=+30, vr=0` → left wheels forward; `vl=0, vr=+30` → right wheels forward. Therefore **`swap_wheels = false`** on SHERIFF. *(OUTLAW still has `INVERT_STEER = true` in `hardware/firmware/outlaw/outlaw.ino` — do not confuse the two vehicles!)*
3. **Control Tuning (`control/config/control_tuning.cfg` & `control/include/control_config.h`):**
   - `pan_sign = -1`
   - `cam_kp = 0.18`, `cam_ki = 0.0`, `cam_kd = 0.0`, `pan_deadband_px = 18.0`, `pan_max_rate_deg_s = 75.0`
   - `w_ref_px = 190.0` (calibrated around ~0.60 m capture target)
   - `max_wheel_pct = 35.0` (field safety cap; raise gradually only after floor tests)
   - `hw_max_wheel_cmd = 100.0`, `swap_wheels = false`, `low_battery_v = 10.2`
4. **Vision & Kalman (`cpp_vision/kalman_tracker.cpp`, `cpp_vision/types.h`):**
   - Size velocities (`vw`, `vh`) strictly zeroed (`q_svel = 0.f`, `transitionMatrix(2,6)=0`, `(3,7)=0`, `statePost[6..7]=0`).
   - On lost frames (`lost_count_ > 0`): `vx`, `vy` zeroed and YOLO runs every frame until re-acquired or dropped.
   - `max_lost_frames = 3`, `conf_threshold = 0.60f`, `detect_every_n = 2`.
   - `PREDICTED` frames commit `statePre`/`errorCovPre` cleanly without being overwritten by stale `statePost`.
5. **ESP32 Serial Link (`control/include/esp32_serial.h`):**
   - POSIX `termios` keeps **`HUPCL` disabled** (`~(PARENB | CSTOPB | CRTSCTS | HUPCL)`) so closing the port does NOT reboot ESP32.
   - `VMIN = 1`, `O_NONBLOCK`, `poll()` disconnect detection, `1.0 s` stale telemetry timeout, strict `{...}` + `std::isfinite()` + mandatory `vbat/vl/vr/tof` parsing, and safe `tcdrain()`/`tcflush()`.
6. **Cross-Platform & UI Contracts:**
   - `hardware/outlaw_controller`: `#ifdef __APPLE__` OpenGL 3.2 Core Profile (`#version 150`, `GL_SILENCE_DEPRECATION`), POSIX `<netinet/in.h>` + `<sys/time.h>`, Controls-tab ImGui ColorStack crash fixed (`is_rebinding`).
   - `server/vehicle_link.{h,cpp}`: `seconds_since_rx()`, `DUPLICATE_WINDOW_S = 2.0`, `stop_requested_` shutdown-race fix, fresh `last_rx_ms_` on connect/reconnect, and atomic `ack_cache_` clear on new `COMMAND`.
   - `cpp_vision/server_bridge.h`: sends ToF-fused or pinhole `target_dist_m`, true `target_heading_deg` across all stages (1..5), maps `MissionState::CAPTURE` → `"NOTIFY"` (lights up 3D SHERIFF police strobe), and enforces `START_MISSION`/`STOP` + 5 s link-loss stop.

---

## 3. Summary of Changes Made on 2026-12-26 (`integration/final`)

- **Branch unification:** Merged `hardware/cleanup-and-fixes`, `control-integration`, and `fix/ui-ack` onto `integration/final`; deleted 5 stray root files accidentally committed in `f7c23de` (`CMakeLists.txt`, `main.cpp`, `server_bridge.h`, `vehicle_link.{h,cpp}`) and moved the `vehicle_link` updates properly into `server/vehicle_link.{h,cpp}`.
- **Unit alignment:** Switched control/serial/tests from legacy `hw_max_wheel_cmd = 1.5` to percent-native `100.0` matching `sheriff_son.ino`.
- **Hardening & bug fixes (caught via 3-agent Implementer/Verifier/Bug-Hunter loop):**
  - Truncated ESP32 JSON & `NaN` battery rejection + RX buffer newline resync.
  - Atomic `load_control_config()` + fail-fast on broken existing config + repo-root config path discovery.
  - Fixed `outlaw_controller` Controls-tab ImGui ColorStack crash + added macOS OpenGL 3.2 Core Profile support.
  - Fixed `VehicleLink::run()`/`stop()` startup deadlock, reconnect `last_rx_ms_`, and 2 s `STOP` cache masking after `START_MISSION`.
  - Fixed Kalman `PREDICTED` frame overwrite + `!active_` `mark_missed()` guard.
  - Added `cpp_vision/run_sheriff.sh` (LF, `100755`) preflight launcher + `.gitattributes` `*.sh text eol=lf`.
  - Added optional `swap_wheels` (default `false` after live wiring test) at ESP32 serial boundary.
  - Fixed missing 3D OUTLAW in `sheriff_gcs`: added `target_dist_m` (front-ToF fused when centered & close, pinhole fallback otherwise), `target_heading_deg`, `CAPTURE → NOTIFY` strobe, 3D bearing alignment in `DigitalTwinRenderer.cpp`, and aligned UI default parameters in `ControlConsolePanel.{hpp,cpp}`.
- **Live Hardware & Integration Verified (2026-12-26):**
  - `control_unit_tests`: **1421/1421 PASS** on Windows MSVC, Windows GCC, and **Raspberry Pi 4 ARM64 GCC 14.2**.
  - `server` validator + storage tests: **53/53 PASS**; `sheriff_server.exe`, `sheriff_gcs.exe`, `outlaw_controller.exe` all built with 0 errors.
  - Real Pi 4 (`IMX708` + NCNN `best_320_int8_ncnn_model` + `kalman_tracker`) + real ESP32 (`SELF_CHECK PASS`, Stage 1 & Stage 2) + live Wi-Fi GCS (`Pi 4 → sheriff_server → sheriff_gcs`, 3D OUTLAW rendering live, `test_live.db` recorded 3,151 telemetry rows & 55 events, 0 rejected packets).

---

## 4. Quick Build & Run Commands

- **Raspberry Pi 4 (`~/project-sheriff`):**
  ```bash
  git pull
  cmake -S control -B control/build && cmake --build control/build -j4 && ./control/build/control_unit_tests
  cmake -S cpp_vision -B cpp_vision/build && cmake --build cpp_vision/build -j4
  cd cpp_vision && ./run_sheriff.sh <1..5> [monitor] [--dry-run] [--server ws://<PC_IP>:8000/ws/vehicle --key <KEY>]
  ```
- **Windows PC (Ground Station & OUTLAW):**
  - Server: `.\server\build\Release\sheriff_server.exe --port 8000 --key sheriff123 --db server\build\test_live.db`
  - GCS UI (run from `visualization_cpp/`): `.\build\Release\sheriff_gcs.exe`
  - OUTLAW Controller: `.\hardware\outlaw_controller\build\outlaw_controller.exe`

---

## 5. Current Open Items & Full Roadmap

See **`docs/AGENT_STATE.md`** for the live status log, known hardware item (**Right ToF cable loose — showed `tof_ok:[1,1,0]` on last boot; tighten GPIO 5 / I2C + reset ESP32**), and the complete step-by-step roadmap to the final professor demo.
