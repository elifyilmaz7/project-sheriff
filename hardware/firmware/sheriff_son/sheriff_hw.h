#ifndef SHERIFF_HW_H
#define SHERIFF_HW_H

#include <stdint.h>

typedef enum
{
  HW_OK = 0,
  HW_ERR_INIT = -1,
  HW_ERR_TOF_SENSOR = -2,
  HW_ERR_LOW_BATTERY = -3,
  HW_ERR_WATCHDOG = -4
} hw_status_t;

// INPUT (Control / Pi 4 / PC): Raspberry Pi veya PC -> ESP32
typedef struct
{
  float target_wheel_l_pct; // -100.0 .. +100.0 %
  float target_wheel_r_pct; // -100.0 .. +100.0 %
  float camera_pan_deg;     // -75.0 .. +75.0 deg
  uint8_t servo_override;   // 1 = Manuel UI override, 0 = Auto PID
  uint8_t alert_notify;     // 1 = Polis cakari + Buzzer, 0 = Kapali
  uint8_t emergency_stop;   // 1 = E-Stop
  uint32_t timestamp_ms;
} hw_actuator_cmd_t;

// OUTPUT: ESP32 -> Raspberry Pi / PC
typedef struct
{
  float applied_wheel_l_pct;   // -100.0 .. +100.0 %
  float applied_wheel_r_pct;   // -100.0 .. +100.0 %
  float motor_outputs_pct[4];  // 0 = FL, 1 = BL, 2 = FR, 3 = BR (-100.0 .. +100.0 %)
  float current_pan_deg;       // -75.0 .. +75.0 deg
  uint16_t tof_distance_mm[3]; // 0 = Sol, 1 = Orta, 2 = Sag (mm, 0xFFFF = gecersiz)
  float battery_voltage_v;     // Filtrelenmis 3S LiPo voltaji (V)
  uint8_t watchdog_tripped;    // 1 = Watchdog motorlari kesti
  uint32_t timestamp_ms;
} hw_sensor_telemetry_t;

hw_status_t hw_init(void);
hw_status_t hw_apply_command(const hw_actuator_cmd_t *cmd);
hw_status_t hw_read_telemetry(hw_sensor_telemetry_t *out);
void hw_emergency_stop(void);
hw_status_t hw_run_self_check(void);

#endif
