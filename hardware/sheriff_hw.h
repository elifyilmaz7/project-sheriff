#ifndef SHERIFF_HW_H
#define SHERIFF_HW_H

#include <cstdint>

typedef enum
{
  HW_OK = 0,
  HW_ERR_INIT = -1,
  HW_ERR_TOF_SENSOR = -2,
  HW_ERR_LOW_BATTERY = -3,
  HW_ERR_WATCHDOG = -4
} hw_status_t;

// INPUT(Control): Raspberry -> ESP32
typedef struct
{
  float target_v_left_mps;
  float target_v_right_mps;
  float camera_pan_deg;
  uint8_t servo_override; // 1 = Manuel UI override, 0 = Auto PID
  uint8_t alert_notify;   // 1 = Buzzer, 0 = No target (offline)
  uint8_t emergency_stop; // 1 = E_Stop
  uint32_t timestamp_ms;
} hw_actuator_cmd_t;

// OUTPUT: ESP32 -> Rasberry(Comtrol and Server)
typedef struct
{
  float measured_v_left_mps;
  float measured_v_right_mps;
  float motor_speeds_mps[4]; // 0 = FL, 1 = BL, 2 = FR, 3 = BR
  float current_pan_deg;
  uint16_t tof_distance_mm[3]; // 0 = left, 1 = mid, 2 = right
  float battery_voltage_v;
  uint8_t watchdog_tripped; // 1 = 300ms watchdog
  uint32_t timestamp_ms;
} hw_sensor_telemetry_t;

hw_status_t hw_init(void);
hw_status_t hw_apply_command(const hw_actuator_cmd_t *cmd);
hw_status_t hw_read_telemetry(hw_sensor_telemetry_t *out);
void hw_emergency_stop(void);
hw_status_t hw_run_self_check(void);

#endif