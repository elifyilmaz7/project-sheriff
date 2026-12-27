# Project SHERIFF — AI Agent Handoff & Engineering Rules

> **Read this file and `docs/AGENT_STATE.md` BEFORE making any edits.**  
> This document keeps all teammates' AI assistants (Claude, Gemini, Codex, Cursor, Antigravity) synchronized on the real hardware state, verified contracts, and remaining roadmap.

---

## 1. Active Branch & Git Policy

- **Active integration branch:** `integration/final` (on GitHub: `origin/integration/final`).
  - Integrates `main` (`02f4638`) + `origin/hardware/cleanup-and-fixes` (`bd79bcd`) + `origin/control-integration` (`2d5d5d3`) + `origin/fix/ui-ack` (`5dbe576`) with 0 conflicts, plus all Faz 1, Faz 2 & Faz 3 field fixes.
- **Do NOT push directly to `main`** unless the team explicitly approves final merge/PR after full floor demo verification (with V2 shell + 3 ToFs + full battery).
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
   - Pi camera (`IMX708`) is mounted **upside-down** (CSI ribbon exits the top so it never snags during pan) and tilted slightly downward (~10–15°) on the RoboPan bracket; software corrects orientation via `camera_rotate_180 = true`.
2. **ESP32 Firmware (`hardware/firmware/sheriff_son/sheriff_son.ino` + `sheriff_hw.h`):**
   - **Unit:** percent-native **`-100.0 .. +100.0 %`** (`MAX_WHEEL_PCT = 100.0f`, `WHEEL_DEADBAND_PCT = 1.0f`, `HW_MIN_PWM = 65`).
   - **Telemetry:** `TELEMETRY_PERIOD_MS = 33` (~30 Hz), **Watchdog:** `WATCHDOG_TIMEOUT_MS = 500` ms.
   - **Verified `SELF_CHECK` response on real ESP32:**  
     `{"self_check":"PASS","mode":"HW_OPEN_LOOP_TOF","unit":"pct","max_wheel":100,"tel_ms":33,"wd_ms":500,"tof_ok":[1,1,1]}`
   - **SHERIFF L298N Motor Wiring (Verified Live):** `vl=+30, vr=0` → left wheels forward; `vl=0, vr=+30` → right wheels forward. Therefore **`swap_wheels = false`** on SHERIFF. *(OUTLAW still has `INVERT_STEER = true` in `hardware/firmware/outlaw/outlaw.ino` — do not confuse the two vehicles!)*
3. **Control Tuning (`control/config/control_tuning.cfg` & `control/include/control_config.h`):**
   - `camera_rotate_180 = true` (edit to `false` without recompiling if camera is ever remounted right-side-up)
   - `pan_sign = -1`, `cam_kp = 0.28`, `cam_ki = 0.0`, `cam_kd = 0.0`, `pan_deadband_px = 18.0`, `pan_max_rate_deg_s = 110.0`
   - `speed_kp = 0.25`, `w_ref_px = 390.0` (ruler-calibrated from `100 cm @ w≈175 px` → stops & captures at `~45 cm`), `capture_dist_mm = 450.0`
   - `max_wheel_pct = 48.0` (indoor chase speed; fine-tune on full battery after V2 shell assembly)
   - `SpeedController` zeros wheel command when `w_ref_px - w <= 12 px` (eliminates sub-friction motor stall hum); Stage 5 triggers visual capture at `w >= 0.90 * w_ref_px` and maintains continuous `CAPTURE (al=1)` across transient 1-frame Kalman coasts once earned by YOLO.
   - `hw_max_wheel_cmd = 100.0`, `swap_wheels = false`, `low_battery_v = 10.2`
4. **Vision, Kalman & Live Stream (`cpp_vision/`):**
   - Size velocities (`vw`, `vh`) strictly zeroed (`q_svel = 0.f`, `transitionMatrix(2,6)=0`, `(3,7)=0`, `statePost[6..7]=0`).
   - On lost frames (`lost_count_ > 0`): `vx`, `vy` zeroed and YOLO runs every frame until re-acquired or dropped.
   - `max_lost_frames = 3`, `conf_threshold = 0.60f`, `detect_every_n = 2`.
   - `PREDICTED` frames commit `statePre`/`errorCovPre` cleanly without being overwritten by stale `statePost`.
   - `cpp_vision/mjpeg_server.h`: optional zero-dependency HTTP MJPEG live camera preview (`--stream [port]`, default `8080`, zero CPU when no browser is connected).
5. **ESP32 Serial Link (`control/include/esp32_serial.h` & `cpp_vision/run_sheriff.sh`):**
   - `run_sheriff.sh` initializes the serial port to `115200 cs8 -cstopb -parenb -crtscts raw -echo -ixon -ixoff -hupcl` before launching `kalman_tracker` (fixes cold-boot `9600 → 115200` blank telemetry).
   - POSIX `termios` keeps **`HUPCL` disabled**, clears `IXON | IXOFF | IXANY`, settles `20 ms` after `tcsetattr` before `tcflush`, uses `VMIN = 1`, `O_NONBLOCK`, `poll()` disconnect detection, `1.0 s` stale telemetry timeout, strict `{...}` + `std::isfinite()` + mandatory `vbat/vl/vr/tof` parsing, and safe `tcdrain()`/`tcflush()`.
6. **3D-Printed V2 Shell CAD (`hardware/cad/`):**
   - `sheriff_shell_v1_orig.blend` (untouched backup), `sheriff_shell_v2.blend` (edited in Blender 5.3, mm scale), `SHERIFF_ON_v2.stl` (`134.13 × 152.00 × 86.40 mm`, watertight) & `SHERIFF_ARKA_v2.stl` (`125.00 × 152.00 × 98.40 mm`, watertight).
   - Features: 3 flat vertical ToF facets (`35° / 0° / 35°`, `29 mm` flat side seats, `90.5 mm` center seat) with `16.4 × 3.0 mm` Dupont slots + `5.0 mm` inner collars, closed roof with `20 × 4 mm` CSI ribbon slit + `9.5 × 5.0 mm` MG90S servo wire hole, and snug horizontal `29 × 22 mm` `IC104` rear switch cutout (all original glue tabs, wheel arches, side vents, lightbar, and `OUTLAW` meshes preserved).
7. **Cross-Platform & UI Contracts:**
   - `hardware/outlaw_controller`: `#ifdef __APPLE__` OpenGL 3.2 Core Profile (`#version 150`, `GL_SILENCE_DEPRECATION`), POSIX `<netinet/in.h>` + `<sys/time.h>`, Controls-tab ImGui ColorStack crash fixed (`is_rebinding`).
   - `server/vehicle_link.{h,cpp}`: `seconds_since_rx()`, `DUPLICATE_WINDOW_S = 2.0`, `stop_requested_` shutdown-race fix, fresh `last_rx_ms_` on connect/reconnect, and atomic `ack_cache_` clear on new `COMMAND`.
   - `cpp_vision/server_bridge.h`: sends ToF-fused or ruler-calibrated pinhole `target_dist_m` (`ref_dist_m * w_ref_px / w`), true `target_heading_deg` across all stages (1..5), maps `MissionState::CAPTURE` → `"NOTIFY"` (lights up 3D SHERIFF police strobe), and enforces `START_MISSION`/`STOP` + 5 s link-loss stop.

---

## 3. Summary of Recent Changes (`integration/final`)

- **2026-12-26 (Faz 1 & Faz 2):** Branch unification (`hardware/cleanup-and-fixes`, `control-integration`, `fix/ui-ack`), `%100` unit sync, serial/JSON/Kalman/VehicleLink/macOS hardening, `run_sheriff.sh`, front-ToF distance fusion, 3D OUTLAW bearing alignment, UI defaults sync.
- **2026-12-27 (Faz 3 — Field Floor Tests, V2 Shell CAD & Live Stream):**
  - `4efe9b9`: Configurable `camera_rotate_180 = true` in `Camera::read()` + `control_tuning.cfg` for upside-down camera mount.
  - `04e3611`: Fixed cold-boot `9600 → 115200` serial telemetry silence (`run_sheriff.sh` full `stty 115200 raw` + `esp32_serial.h` `IXOFF/IXANY` + `20 ms` settle); increased pan speed (`cam_kp = 0.28`, `pan_max_rate_deg_s = 110`).
  - `e9e3643`: Eliminated low-speed motor stall buzz near `w_ref_px` (`SpeedController` `12 px` deadband) and added `90%` visual capture margin for reliable Stage 5 `CAPTURE` without front ToF.
  - `4559f9e`: Boosted chase speed (`speed_kp = 0.35`, `max_wheel_pct = 48.0`) and prevented 1-frame Kalman alert stutter once `CAPTURE` is earned.
  - `c7a3454`: Ruler-calibrated capture distance (`100 cm @ w≈175 px` → `w_ref_px = 390.0`, `capture_dist_mm = 450.0`, `speed_kp = 0.25`) synced across `control_tuning.cfg`, `control_config.h`, and `ServerBridge`.
  - `7c42b02`: Added zero-dependency HTTP MJPEG live camera preview (`cpp_vision/mjpeg_server.h`, `--stream [port]`) for wireless headless browser viewing over SSH.
  - Modeled & exported watertight **V2 SHERIFF shell** in Blender (`hardware/cad/sheriff_shell_v2.blend`, `SHERIFF_ON_v2.stl`, `SHERIFF_ARKA_v2.stl`) and verified live Stage 1, 2, 4, 5 + OUTLAW chase + full GCS/Server/Stream rehearsal (`control_unit_tests`: **1440/1440 PASS**, `throttled=0x0`, `wd=0`).

---

## 4. Quick Build & Run Commands

- **Raspberry Pi 4 (`~/project-sheriff`):**
  ```bash
  git pull
  cmake -S control -B control/build && cmake --build control/build -j4 && ./control/build/control_unit_tests
  cmake -S cpp_vision -B cpp_vision/build && cmake --build cpp_vision/build -j4
  cd cpp_vision && ./run_sheriff.sh <1..5> [monitor] [--dry-run] [--stream [8080]] [--server ws://<PC_IP>:8000/ws/vehicle --key <KEY>]
  ```
- **Windows PC (Ground Station & OUTLAW):**
  - Server: `.\server\build\Release\sheriff_server.exe --port 8000 --key sheriff123 --db server\build\demo_test.db`
  - GCS UI (run from `visualization_cpp/`): `.\build\Release\sheriff_gcs.exe`
  - OUTLAW Controller: `.\hardware\outlaw_controller\build\outlaw_controller.exe`
  - Live Pi Camera (optional, when `--stream` is active): `http://<PI_IP>:8080/`

---

## 5. Current Open Items & Remaining Roadmap

See **`docs/AGENT_STATE.md`** for the live status log and the short remaining checklist:
1. Charge SHERIFF 3S 18650 pack to full (`~12.4–12.6 V`) before next floor tests.
2. 3D-print & assemble V2 shell (`hardware/cad/SHERIFF_ON_v2.stl` + `SHERIFF_ARKA_v2.stl`), mount all 3 ToFs horizontally (`35° / 0° / 35°`), verify `tof_ok:[1,1,1]`, and run **Stage 3 (`AVOID`) + full Stage 5** on full battery.
3. Final full-system rehearsal (GCS + Server + Replay + OUTLAW) → merge `integration/final → main`.
