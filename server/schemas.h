// Message formats between SHERIFF, the Server and the UI.
// Every message is one JSON object; its "type" field says which rules below apply.
#pragma once

#include <string>
#include <vector>

namespace sheriff {

// ---------- limits ----------
constexpr double PAN_LIMIT = 75.0;      // deg, camera can turn -75..+75
constexpr double WHEEL_LIMIT = 100.0;   // wheel command in percent: -100 full reverse, 0 stop, +100 full forward
constexpr int TOF_MAX = 2000;           // mm, longest ToF reading we accept
constexpr double IMAGE_WIDTH = 640.0;   // px
constexpr double BATTERY_MAX = 20.0;    // V

// ---------- allowed text values ----------
// The 8 mission phases reported by Control
const std::vector<std::string> PHASES = {
    "PATROL", "ACQUIRE", "PURSUIT", "LOST", "APPROACH", "ALIGN", "DOCUMENT", "NOTIFY"};

// Events the vehicle sends when something happens
const std::vector<std::string> EVENT_NAMES = {
    "PHASE_CHANGE", "TARGET_FOUND", "TARGET_LOST", "TARGET_STOPPED",
    "OBSTACLE_STOP", "CAPTURE_LOGGED", "WATCHDOG_TRIP", "LOW_BATTERY"};

const std::vector<std::string> SOURCES = {"sheriff", "sim"};
const std::vector<std::string> DET_SOURCES = {"YOLO", "KALMAN"};
const std::vector<std::string> ACTIONS = {"START_MISSION", "STOP"};

// ---------- reasons sent back when a message is rejected ----------
namespace reason {
const std::string BAD_JSON = "bad_json";            // not JSON, or not a JSON object
const std::string UNKNOWN_TYPE = "unknown_type";    // "type" missing or not known
const std::string MISSING_FIELD = "missing_field";  // a required field is missing
const std::string UNKNOWN_FIELD = "unknown_field";  // a field that is not in the format
const std::string WRONG_TYPE = "wrong_type";        // e.g. text where a number is expected
const std::string OUT_OF_RANGE = "out_of_range";    // number outside its limits
const std::string UNKNOWN_VALUE = "unknown_value";  // text not in the allowed list
const std::string INCONSISTENT = "inconsistent";    // fields contradict each other
const std::string BAD_SEQ = "bad_seq";              // seq did not go up
}  // namespace reason

// ---------- message types ----------
// From the vehicle to the Server
const std::vector<std::string> VEHICLE_TYPES = {"telemetry", "event", "heartbeat", "ping", "pong", "ack"};
// From the UI to the Server (commands)
const std::vector<std::string> COMMAND_TYPES = {"COMMAND", "TUNE_PARAMS", "SERVO_OVERRIDE"};

/*
 Field list of each message ( ? = may be missing or null )

 telemetry  (vehicle, about 30 per second)
   type, source, seq >= 0, t >= 0, phase, visible (bool),
   det_source?  "YOLO" | "KALMAN"
   err_x?       -320..320 px      target distance from image centre
   ex_norm?     -1..1             err_x / 320
   w?           0..640 px         target box width
   conf?        0..1              detection confidence
   target_dist_m? >= 0
   pan_deg      -75..75
   heading_err_deg?    -75..75
   target_heading_deg? -180..180
   wheel_l, wheel_r    -100..100 %  wheel command Control gives each side
   motors_m4    4 values, -100..100 %  what the ESP32 applies (FL, BL, FR, BR)
   tof          3 values, 0..2000 mm or null (left, front, right)
   battery_v    0..20
   wd           0 or 1            watchdog tripped
   capture_count_s >= 0 (integer)
   rules: in PATROL and LOST err_x, ex_norm, w, conf must be null;
          visible = true needs err_x, w and conf.

 event      type, source, seq, t, event (EVENT_NAMES), phase, data? (object)
 heartbeat  type, source, seq, t
 ping/pong  type, id (integer)
 ack        type, cmd_id, ok (bool), reason? (text)

 COMMAND        cmd_id, type, action (START_MISSION | STOP)
 TUNE_PARAMS    cmd_id, type, and at least one of:
                servo_pid?, steer_pid?, speed_pid?  3 numbers each, none negative
                w_ref? 0 < w_ref <= 640, capture_dist_m? > 0, capture_time_s? > 0 (integer)
 SERVO_OVERRIDE cmd_id, type, servo_override_en (bool),
                servo_override_deg? -75..75, needed when servo_override_en is true
*/

}  // namespace sheriff
