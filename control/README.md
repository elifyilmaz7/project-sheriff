# Control Module (MOD-CTRL)

Header-only C++17 control library for Project SHERIFF. Designed to be included directly from the Raspberry Pi 4 vision loop (`main.cpp`) with zero external dependencies.

## Layout

- `include/pid.h` — PID with `dt` clamping, conditional anti-windup, and filtered derivative
- `include/control_config.h` — tuning parameters and plain `key = value` loader
- `include/camera_controller.h` — pan servo tracker (`±75°`, rate limit, `pan_sign`/`pan_trim_deg`)
- `include/drive_controller.h` — forward speed (`w_ref_px` + ToF braking) and differential heading with slew limiter
- `include/obstacle_avoider.h` — 3× VL53L0X ToF steering offset with target-vs-obstacle front suppression
- `include/sheriff_controller.h` — 5-stage field-test router and full mission state machine
- `include/esp32_serial.h` — Pi 4 POSIX USB serial bridge (`% <-> [-1.5, +1.5]`, `pan`, `vbat`, `tof`, E-STOP on exit)
- `config/control_tuning.cfg` — field-editable tuning file (no recompile needed)
- `cpp_model_training/` — Raspberry Pi 4 YOLO/NCNN + Kalman vision loop integrated with `control/include/` and ESP32 serial
- `tests/test_control_units.cpp` — standalone synthetic unit & closed-loop tests for Stages 1–5
- `TUNING_GUIDE.md` — 1-page field tuning runbook

## Build & Run Unit Tests

```bash
g++ -std=c++17 -Wall -Wextra -I control/include control/tests/test_control_units.cpp -o control_unit_tests
./control_unit_tests
```
