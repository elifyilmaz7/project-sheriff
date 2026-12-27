// Tests for the validator (part 1): the message rules in schemas.h.
#define TEST_GROUP "test_validator"
#include "test_framework.h"
#include "test_tools.h"

using sheriff::json;
using sheriff::Result;
using sheriff::Validator;

namespace {

// A correct telemetry message; tests change one field at a time
json telemetry(const json& changes = json::object()) {
    json msg = {{"type", "telemetry"}, {"source", "sheriff"}, {"seq", 1}, {"t", 1.5}, {"phase", "PURSUIT"},
                {"visible", true}, {"det_source", "YOLO"}, {"err_x", 40.0}, {"ex_norm", 0.125}, {"w", 120.0},
                {"conf", 0.9}, {"pan_deg", 10.0}, {"wheel_l", 60.0}, {"wheel_r", 40.0},
                {"motors_m4", json::array({60.0, 60.0, 40.0, 40.0})}, {"tof", json::array({800, nullptr, 1200})},
                {"battery_v", 11.8}, {"wd", 0}, {"capture_count_s", 0}};
    msg.update(changes);
    return msg;
}

json without(json msg, const std::string& field) {
    msg.erase(field);
    return msg;
}

// The messages are given as JSON text, like they come from the network
Result vehicle(Validator& v, const json& msg) { return v.check_vehicle(msg.dump()); }
Result vehicle_text(Validator& v, const std::string& raw) { return v.check_vehicle(raw); }
Result command(Validator& v, const json& msg) { return v.check_command(msg.dump()); }

json pid(double p, double i, double d) { return json::array({p, i, d}); }

}  // namespace

// ---------- vehicle messages ----------

TEST(test_good_telemetry_is_accepted) {
    Validator v;
    Result r = vehicle(v, telemetry());
    CHECK_MSG(r.ok, r.detail);
}

TEST(test_not_json) {
    Validator v;
    CHECK_EQ(vehicle_text(v, "hello").reason, "bad_json");
}

TEST(test_json_list_is_not_a_message) {
    Validator v;
    CHECK_EQ(vehicle_text(v, "[1, 2]").reason, "bad_json");
}

TEST(test_unknown_type) {
    Validator v;
    CHECK_EQ(vehicle(v, {{"type", "selfie"}}).reason, "unknown_type");
}

TEST(test_missing_field) {
    Validator v;
    CHECK_EQ(vehicle(v, without(telemetry(), "pan_deg")).reason, "missing_field");
}

TEST(test_unknown_field) {
    Validator v;
    CHECK_EQ(vehicle(v, telemetry({{"color", "red"}})).reason, "unknown_field");
}

static void out_of_range(const json& changes) {
    Validator v;
    CHECK_EQ(vehicle(v, telemetry(changes)).reason, "out_of_range");
}
static const testing::Register out_of_range_tests[] = {
    {TEST_GROUP, "test_out_of_range[pan_deg-90]", [] { out_of_range({{"pan_deg", 90}}); }},          // camera limit is 75 deg
    {TEST_GROUP, "test_out_of_range[wheel_l-120.0]", [] { out_of_range({{"wheel_l", 120.0}}); }},    // wheels are -100..100 %
    {TEST_GROUP, "test_out_of_range[motors_m4-value2]",
     [] { out_of_range({{"motors_m4", json::array({10.0, 10.0, 10.0})}}); }},                        // needs 4 values
    {TEST_GROUP, "test_out_of_range[tof-value3]",
     [] { out_of_range({{"tof", json::array({800, 2500, 100})}}); }},                                // ToF max is 2000 mm
    {TEST_GROUP, "test_out_of_range[battery_v-30]", [] { out_of_range({{"battery_v", 30}}); }},
};

TEST(test_wrong_type) {
    Validator v;
    CHECK_EQ(vehicle(v, telemetry({{"seq", "one"}})).reason, "wrong_type");
}

TEST(test_unknown_phase) {
    Validator v;
    CHECK_EQ(vehicle(v, telemetry({{"phase", "DANCING"}})).reason, "unknown_value");
}

TEST(test_target_values_in_lost) {
    Validator v;
    CHECK_EQ(vehicle(v, telemetry({{"phase", "LOST"}})).reason, "inconsistent");
}

TEST(test_visible_without_conf) {
    Validator v;
    CHECK_EQ(vehicle(v, without(telemetry(), "conf")).reason, "inconsistent");
}

TEST(test_lost_without_target_is_fine) {
    Validator v;
    Result r = vehicle(v, telemetry({{"phase", "LOST"}, {"visible", false}, {"det_source", nullptr}, {"err_x", nullptr},
                                     {"ex_norm", nullptr}, {"w", nullptr}, {"conf", nullptr}}));
    CHECK_MSG(r.ok, r.detail);
}

TEST(test_seq_must_go_up) {
    Validator v;
    CHECK(vehicle(v, telemetry({{"seq", 5}})).ok);
    CHECK_EQ(vehicle(v, telemetry({{"seq", 5}})).reason, "bad_seq");
    CHECK_EQ(vehicle(v, telemetry({{"seq", 3}})).reason, "bad_seq");
    CHECK(vehicle(v, telemetry({{"seq", 6}})).ok);
}

TEST(test_seq_starts_again_after_reconnect) {
    Validator v;
    vehicle(v, telemetry({{"seq", 5}}));
    v.reset_seq();
    CHECK(vehicle(v, telemetry({{"seq", 1}})).ok);
}

TEST(test_counters) {
    Validator v;
    vehicle(v, telemetry());
    vehicle_text(v, "hello");
    vehicle_text(v, "{bad");
    CHECK_EQ(v.accepted(), 1);
    CHECK_EQ(json(v.rejected()).at("bad_json"), 2);
}

TEST(test_event_and_heartbeat) {
    Validator v;
    CHECK(vehicle(v, {{"type", "event"}, {"source", "sheriff"}, {"seq", 1}, {"t", 2.0},
                      {"event", "TARGET_FOUND"}, {"phase", "ACQUIRE"}}).ok);
    CHECK(vehicle(v, {{"type", "heartbeat"}, {"source", "sheriff"}, {"seq", 1}, {"t", 2.0}}).ok);
    CHECK_EQ(vehicle(v, {{"type", "event"}, {"source", "sheriff"}, {"seq", 2}, {"t", 2.0},
                         {"event", "PARTY"}, {"phase", "ACQUIRE"}}).reason, "unknown_value");
}

// ---------- commands from the UI ----------

TEST(test_start_mission) {
    Validator v;
    CHECK(command(v, {{"type", "COMMAND"}, {"cmd_id", 1}, {"action", "START_MISSION"}}).ok);
}

TEST(test_rejected_command_gets_an_ack) {
    Validator v;
    Result r = command(v, {{"type", "COMMAND"}, {"cmd_id", 2}, {"action", "FLY"}});
    CHECK_EQ(r.reason, "unknown_value");
    std::optional<json> ack = v.make_ack(r);
    CHECK(ack.has_value());
    CHECK_EQ(*ack, {{"type", "ack"}, {"cmd_id", 2}, {"ok", false}, {"reason", "unknown_value"}});
}

TEST(test_no_ack_without_cmd_id) {
    Validator v;
    CHECK(!v.make_ack(command(v, {{"type", "COMMAND"}, {"action", "STOP"}})).has_value());
}

TEST(test_tune_gains) {
    Validator v;
    CHECK(command(v, {{"type", "TUNE_PARAMS"}, {"cmd_id", 3}, {"steer_pid", pid(0.03, 0, 0)}}).ok);
}

TEST(test_negative_gain) {
    Validator v;
    CHECK_EQ(command(v, {{"type", "TUNE_PARAMS"}, {"cmd_id", 4}, {"steer_pid", pid(-1, 0, 0)}}).reason, "out_of_range");
}

TEST(test_nothing_to_change) {
    Validator v;
    CHECK_EQ(command(v, {{"type", "TUNE_PARAMS"}, {"cmd_id", 5}}).reason, "missing_field");
}

TEST(test_vmax_no_longer_exists) {
    Validator v;
    CHECK_EQ(command(v, {{"type", "TUNE_PARAMS"}, {"cmd_id", 6}, {"vmax", 1.0}}).reason, "unknown_field");
}

TEST(test_capture_time_must_be_whole) {
    Validator v;
    CHECK_EQ(command(v, {{"type", "TUNE_PARAMS"}, {"cmd_id", 7}, {"capture_time_s", 2.5}}).reason, "wrong_type");
}

TEST(test_servo_override) {
    Validator v;
    json msg = {{"type", "SERVO_OVERRIDE"}, {"cmd_id", 8}, {"servo_override_en", true}, {"servo_override_deg", 30}};
    CHECK(command(v, msg).ok);
    msg["cmd_id"] = 9;
    msg["servo_override_deg"] = 100;
    CHECK_EQ(command(v, msg).reason, "out_of_range");
}

TEST(test_override_needs_an_angle) {
    Validator v;
    CHECK_EQ(command(v, {{"type", "SERVO_OVERRIDE"}, {"cmd_id", 10}, {"servo_override_en", true}}).reason, "missing_field");
}

// Control and Hardware send wheel commands in percent; full forward / reverse is still in range
static void wheels_accepted(const json& left, const json& right) {
    Validator v;
    Result r = vehicle(v, telemetry({{"wheel_l", left}, {"wheel_r", right},
                                     {"motors_m4", json::array({left, left, right, right})}}));
    CHECK_MSG(r.ok, r.detail);
}
static const testing::Register wheel_tests[] = {
    {TEST_GROUP, "test_wheel_values_are_percent[100.0--100.0]", [] { wheels_accepted(100.0, -100.0); }},
    {TEST_GROUP, "test_wheel_values_are_percent[60-45]", [] { wheels_accepted(60, 45); }},
    {TEST_GROUP, "test_wheel_values_are_percent[0-0]", [] { wheels_accepted(0, 0); }},
};
