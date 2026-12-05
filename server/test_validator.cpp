// Tests for the validator. Each test prints PASS or FAIL; the program returns 1 if any test fails.
#include <iostream>
#include <string>

#include "validator.h"

using sheriff::json;
using sheriff::Validator;

static int passed = 0, failed = 0;

static void expect(const std::string& name, bool condition) {
    if (condition) {
        passed++;
        std::cout << "PASS  " << name << "\n";
    } else {
        failed++;
        std::cout << "FAIL  " << name << "\n";
    }
}

// A correct telemetry message; tests change one field at a time
static json good_telemetry(long long seq) {
    return json{{"type", "telemetry"}, {"source", "sheriff"}, {"seq", seq}, {"t", 1.5}, {"phase", "PURSUIT"},
                {"visible", true}, {"det_source", "YOLO"}, {"err_x", 40.0}, {"ex_norm", 0.125}, {"w", 120.0},
                {"conf", 0.9}, {"pan_deg", 10.0}, {"wheel_l", 0.6}, {"wheel_r", 0.4},
                {"motors_m4", {0.6, 0.6, 0.4, 0.4}}, {"tof", {800, nullptr, 1200}}, {"battery_v", 11.8},
                {"wd", 0}, {"capture_count_s", 0}};
}

int main() {
    // --- vehicle messages ---
    {
        Validator v;
        expect("good telemetry is accepted", v.check_vehicle(good_telemetry(1)).ok);
    }
    {
        Validator v;
        expect("not JSON -> bad_json", v.check_vehicle(std::string("hello")).reason == "bad_json");
        expect("JSON list -> bad_json", v.check_vehicle(std::string("[1,2]")).reason == "bad_json");
        expect("unknown type", v.check_vehicle(json{{"type", "selfie"}}).reason == "unknown_type");
    }
    {
        Validator v;
        json m = good_telemetry(1);
        m.erase("pan_deg");
        expect("missing field", v.check_vehicle(m).reason == "missing_field");
    }
    {
        Validator v;
        json m = good_telemetry(1);
        m["color"] = "red";
        expect("unknown field", v.check_vehicle(m).reason == "unknown_field");
    }
    {
        Validator v;
        json m = good_telemetry(1);
        m["pan_deg"] = 90;
        expect("pan 90 deg -> out_of_range", v.check_vehicle(m).reason == "out_of_range");
        m = good_telemetry(2);
        m["wheel_l"] = 1.2;
        expect("wheel value 1.2 -> out_of_range", v.check_vehicle(m).reason == "out_of_range");
        m = good_telemetry(3);
        m["motors_m4"] = {0.1, 0.1, 0.1};
        expect("3 motor values -> out_of_range", v.check_vehicle(m).reason == "out_of_range");
        m = good_telemetry(4);
        m["tof"] = {800, 2500, 100};
        expect("tof 2500 mm -> out_of_range", v.check_vehicle(m).reason == "out_of_range");
    }
    {
        Validator v;
        json m = good_telemetry(1);
        m["seq"] = "one";
        expect("seq as text -> wrong_type", v.check_vehicle(m).reason == "wrong_type");
        m = good_telemetry(2);
        m["phase"] = "DANCING";
        expect("unknown phase -> unknown_value", v.check_vehicle(m).reason == "unknown_value");
    }
    {
        Validator v;
        json m = good_telemetry(1);
        m["phase"] = "LOST";
        expect("target values in LOST -> inconsistent", v.check_vehicle(m).reason == "inconsistent");
        m = good_telemetry(2);
        m.erase("conf");
        expect("visible without conf -> inconsistent", v.check_vehicle(m).reason == "inconsistent");
    }
    {
        Validator v;
        v.check_vehicle(good_telemetry(5));
        expect("same seq again -> bad_seq", v.check_vehicle(good_telemetry(5)).reason == "bad_seq");
        expect("older seq -> bad_seq", v.check_vehicle(good_telemetry(3)).reason == "bad_seq");
        expect("newer seq is fine", v.check_vehicle(good_telemetry(6)).ok);
        v.reset_seq();
        expect("after reconnect seq can start again", v.check_vehicle(good_telemetry(1)).ok);
    }
    {
        Validator v;
        v.check_vehicle(good_telemetry(1));
        v.check_vehicle(std::string("hello"));
        v.check_vehicle(std::string("{bad"));
        expect("counters: 1 accepted", v.accepted() == 1);
        expect("counters: 2 bad_json", v.rejected().at("bad_json") == 2);
    }

    // --- commands from the UI ---
    {
        Validator v;
        expect("START_MISSION accepted",
               v.check_command(json{{"type", "COMMAND"}, {"cmd_id", 1}, {"action", "START_MISSION"}}).ok);
        auto r = v.check_command(json{{"type", "COMMAND"}, {"cmd_id", 2}, {"action", "FLY"}});
        expect("unknown action -> unknown_value", r.reason == "unknown_value");
        auto ack = v.make_ack(r);
        expect("rejected command gets an ack with its cmd_id",
               ack && (*ack)["cmd_id"] == 2 && (*ack)["ok"] == false && (*ack)["reason"] == "unknown_value");
        expect("no ack without cmd_id", !v.make_ack(v.check_command(json{{"type", "COMMAND"}})));
    }
    {
        Validator v;
        expect("tune gains accepted",
               v.check_command(json{{"type", "TUNE_PARAMS"}, {"cmd_id", 3}, {"steer_pid", {0.03, 0, 0}}}).ok);
        expect("negative gain -> out_of_range",
               v.check_command(json{{"type", "TUNE_PARAMS"}, {"cmd_id", 4}, {"steer_pid", {-1, 0, 0}}}).reason ==
                   "out_of_range");
        expect("nothing to change -> missing_field",
               v.check_command(json{{"type", "TUNE_PARAMS"}, {"cmd_id", 5}}).reason == "missing_field");
        expect("vmax no longer exists -> unknown_field",
               v.check_command(json{{"type", "TUNE_PARAMS"}, {"cmd_id", 6}, {"vmax", 1.0}}).reason ==
                   "unknown_field");
        expect("capture time 2.5 -> wrong_type",
               v.check_command(json{{"type", "TUNE_PARAMS"}, {"cmd_id", 7}, {"capture_time_s", 2.5}}).reason ==
                   "wrong_type");
    }
    {
        Validator v;
        expect("servo override 30 deg accepted",
               v.check_command(json{{"type", "SERVO_OVERRIDE"}, {"cmd_id", 8}, {"servo_override_en", true},
                                    {"servo_override_deg", 30}}).ok);
        expect("servo override 100 deg -> out_of_range",
               v.check_command(json{{"type", "SERVO_OVERRIDE"}, {"cmd_id", 9}, {"servo_override_en", true},
                                    {"servo_override_deg", 100}}).reason == "out_of_range");
        expect("override on without angle -> missing_field",
               v.check_command(json{{"type", "SERVO_OVERRIDE"}, {"cmd_id", 10}, {"servo_override_en", true}})
                       .reason == "missing_field");
    }

    std::cout << "\n" << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
