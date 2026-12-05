#include "validator.h"

#include <algorithm>
#include <functional>

#include "schemas.h"

namespace sheriff {

namespace {

bool contains(const std::vector<std::string>& list, const std::string& value) {
    return std::find(list.begin(), list.end(), value) != list.end();
}

// Checks the fields of one message. Only the first problem is kept,
// so the reason sent back always points at one clear mistake.
class Checker {
public:
    explicit Checker(const json& msg) : msg_(msg) {}

    bool ok() const { return reason_.empty(); }
    const std::string& reason() const { return reason_; }
    const std::string& detail() const { return detail_; }

    void fail(const std::string& reason, const std::string& detail) {
        if (ok()) {
            reason_ = reason;
            detail_ = detail;
        }
    }

    // true if the field is missing or null
    bool absent(const std::string& name) const {
        return !msg_.contains(name) || msg_.at(name).is_null();
    }

    // Every field in the message must be in this list
    void only_fields(const std::vector<std::string>& names) {
        for (const auto& item : msg_.items()) {
            if (!contains(names, item.key())) fail(reason::UNKNOWN_FIELD, item.key() + ": not allowed");
        }
    }

    // A whole number between min and max
    void integer(const std::string& name, long long min, long long max, bool optional = false) {
        if (!present(name, optional)) return;
        const json& v = msg_.at(name);
        if (!v.is_number_integer()) return fail(reason::WRONG_TYPE, name + ": must be a whole number");
        long long x = v.get<long long>();
        if (x < min || x > max) fail(reason::OUT_OF_RANGE, name + ": out of range");
    }

    // Any number between min and max (both included)
    void number(const std::string& name, double min, double max, bool optional = false) {
        if (!present(name, optional)) return;
        const json& v = msg_.at(name);
        if (!v.is_number()) return fail(reason::WRONG_TYPE, name + ": must be a number");
        double x = v.get<double>();
        if (x < min || x > max) fail(reason::OUT_OF_RANGE, name + ": out of range");
    }

    // A number bigger than 0 and at most max
    void positive(const std::string& name, double max, bool optional = false) {
        if (!present(name, optional)) return;
        const json& v = msg_.at(name);
        if (!v.is_number()) return fail(reason::WRONG_TYPE, name + ": must be a number");
        double x = v.get<double>();
        if (x <= 0 || x > max) fail(reason::OUT_OF_RANGE, name + ": out of range");
    }

    void boolean(const std::string& name, bool optional = false) {
        if (!present(name, optional)) return;
        if (!msg_.at(name).is_boolean()) fail(reason::WRONG_TYPE, name + ": must be true or false");
    }

    // Text that must be one of the allowed values
    void choice(const std::string& name, const std::vector<std::string>& allowed, bool optional = false) {
        if (!present(name, optional)) return;
        const json& v = msg_.at(name);
        if (!v.is_string()) return fail(reason::WRONG_TYPE, name + ": must be text");
        if (!contains(allowed, v.get<std::string>())) fail(reason::UNKNOWN_VALUE, name + ": unknown value");
    }

    void text(const std::string& name, bool optional = false) {
        if (!present(name, optional)) return;
        if (!msg_.at(name).is_string()) fail(reason::WRONG_TYPE, name + ": must be text");
    }

    void object(const std::string& name, bool optional = false) {
        if (!present(name, optional)) return;
        if (!msg_.at(name).is_object()) fail(reason::WRONG_TYPE, name + ": must be an object");
    }

    // A list of exactly `size` numbers, each between min and max (null allowed if nulls_ok)
    void number_list(const std::string& name, size_t size, double min, double max,
                     bool optional = false, bool nulls_ok = false) {
        if (!present(name, optional)) return;
        const json& v = msg_.at(name);
        if (!v.is_array()) return fail(reason::WRONG_TYPE, name + ": must be a list");
        if (v.size() != size) return fail(reason::OUT_OF_RANGE, name + ": needs " + std::to_string(size) + " values");
        for (const json& x : v) {
            if (x.is_null() && nulls_ok) continue;
            if (!x.is_number()) return fail(reason::WRONG_TYPE, name + ": values must be numbers");
            double d = x.get<double>();
            if (d < min || d > max) return fail(reason::OUT_OF_RANGE, name + ": value out of range");
        }
    }

private:
    // Is the field there? A missing required field is an error, a missing optional one is fine.
    bool present(const std::string& name, bool optional) {
        if (!absent(name)) return true;
        if (!optional) fail(reason::MISSING_FIELD, name + ": missing");
        return false;
    }

    const json& msg_;
    std::string reason_;
    std::string detail_;
};

constexpr bool OPTIONAL = true;
constexpr long long BIG = 9'000'000'000'000'000'000LL;  // "no upper limit" for whole numbers
constexpr double HUGE_NUM = 1e18;                       // "no upper limit" for numbers

// ---------- one function per message type ----------

void check_telemetry(Checker& c, const json& m) {
    c.only_fields({"type", "source", "seq", "t", "phase", "visible", "det_source", "err_x", "ex_norm", "w",
                   "conf", "target_dist_m", "pan_deg", "heading_err_deg", "target_heading_deg", "wheel_l",
                   "wheel_r", "motors_m4", "tof", "battery_v", "wd", "capture_count_s"});
    c.choice("source", SOURCES);
    c.integer("seq", 0, BIG);
    c.number("t", 0, HUGE_NUM);
    c.choice("phase", PHASES);
    c.boolean("visible");
    c.choice("det_source", DET_SOURCES, OPTIONAL);
    c.number("err_x", -IMAGE_WIDTH / 2, IMAGE_WIDTH / 2, OPTIONAL);
    c.number("ex_norm", -1, 1, OPTIONAL);
    c.number("w", 0, IMAGE_WIDTH, OPTIONAL);
    c.number("conf", 0, 1, OPTIONAL);
    c.number("target_dist_m", 0, HUGE_NUM, OPTIONAL);
    c.number("pan_deg", -PAN_LIMIT, PAN_LIMIT);
    c.number("heading_err_deg", -PAN_LIMIT, PAN_LIMIT, OPTIONAL);
    c.number("target_heading_deg", -180, 180, OPTIONAL);
    c.number("wheel_l", -WHEEL_LIMIT, WHEEL_LIMIT);
    c.number("wheel_r", -WHEEL_LIMIT, WHEEL_LIMIT);
    c.number_list("motors_m4", 4, -WHEEL_LIMIT, WHEEL_LIMIT);
    c.number_list("tof", 3, 0, TOF_MAX, !OPTIONAL, true);
    c.number("battery_v", 0, BATTERY_MAX);
    c.integer("wd", 0, 1);
    c.integer("capture_count_s", 0, BIG);
    if (!c.ok()) return;

    // tof values must be whole millimetres
    for (const json& r : m.at("tof")) {
        if (!r.is_null() && !r.is_number_integer()) return c.fail(reason::WRONG_TYPE, "tof: values must be whole mm");
    }

    // No target in PATROL and LOST, so the target values must be empty
    std::string phase = m.at("phase").get<std::string>();
    if (phase == "PATROL" || phase == "LOST") {
        if (!c.absent("err_x") || !c.absent("ex_norm") || !c.absent("w") || !c.absent("conf"))
            return c.fail(reason::INCONSISTENT, "target values must be null in PATROL and LOST");
    }
    // A visible target must come with its position, width and confidence
    if (m.at("visible").get<bool>() && (c.absent("err_x") || c.absent("w") || c.absent("conf")))
        return c.fail(reason::INCONSISTENT, "visible target needs err_x, w and conf");
}

void check_event(Checker& c, const json&) {
    c.only_fields({"type", "source", "seq", "t", "event", "phase", "data"});
    c.choice("source", SOURCES);
    c.integer("seq", 0, BIG);
    c.number("t", 0, HUGE_NUM);
    c.choice("event", EVENT_NAMES);
    c.choice("phase", PHASES);
    c.object("data", OPTIONAL);
}

void check_heartbeat(Checker& c, const json&) {
    c.only_fields({"type", "source", "seq", "t"});
    c.choice("source", SOURCES);
    c.integer("seq", 0, BIG);
    c.number("t", 0, HUGE_NUM);
}

void check_ping_pong(Checker& c, const json&) {
    c.only_fields({"type", "id"});
    c.integer("id", -BIG, BIG);
}

void check_ack(Checker& c, const json&) {
    c.only_fields({"type", "cmd_id", "ok", "reason"});
    c.integer("cmd_id", -BIG, BIG);
    c.boolean("ok");
    c.text("reason", OPTIONAL);
}

void check_command(Checker& c, const json&) {
    c.only_fields({"type", "cmd_id", "action"});
    c.integer("cmd_id", -BIG, BIG);
    c.choice("action", ACTIONS);
}

void check_tune_params(Checker& c, const json&) {
    const std::vector<std::string> values = {"servo_pid", "steer_pid", "speed_pid", "w_ref",
                                             "capture_dist_m", "capture_time_s"};
    std::vector<std::string> fields = {"type", "cmd_id"};
    fields.insert(fields.end(), values.begin(), values.end());
    c.only_fields(fields);
    c.integer("cmd_id", -BIG, BIG);
    // PID gains: 3 numbers (P, I, D), none of them negative
    c.number_list("servo_pid", 3, 0, HUGE_NUM, OPTIONAL);
    c.number_list("steer_pid", 3, 0, HUGE_NUM, OPTIONAL);
    c.number_list("speed_pid", 3, 0, HUGE_NUM, OPTIONAL);
    c.positive("w_ref", IMAGE_WIDTH, OPTIONAL);
    c.positive("capture_dist_m", HUGE_NUM, OPTIONAL);
    c.integer("capture_time_s", 1, BIG, OPTIONAL);
    if (!c.ok()) return;

    // Only changed values are sent, but at least one is needed
    bool any = std::any_of(values.begin(), values.end(), [&](const std::string& f) { return !c.absent(f); });
    if (!any) c.fail(reason::MISSING_FIELD, "nothing to change");
}

void check_servo_override(Checker& c, const json& m) {
    c.only_fields({"type", "cmd_id", "servo_override_en", "servo_override_deg"});
    c.integer("cmd_id", -BIG, BIG);
    c.boolean("servo_override_en");
    c.number("servo_override_deg", -PAN_LIMIT, PAN_LIMIT, OPTIONAL);
    if (!c.ok()) return;

    if (m.at("servo_override_en").get<bool>() && c.absent("servo_override_deg"))
        c.fail(reason::MISSING_FIELD, "angle needed when override is on");
}

using CheckFn = std::function<void(Checker&, const json&)>;

// Which function checks which message type
const std::map<std::string, CheckFn> VEHICLE_CHECKS = {
    {"telemetry", check_telemetry}, {"event", check_event}, {"heartbeat", check_heartbeat},
    {"ping", check_ping_pong},      {"pong", check_ping_pong}, {"ack", check_ack}};

const std::map<std::string, CheckFn> COMMAND_CHECKS = {
    {"COMMAND", check_command}, {"TUNE_PARAMS", check_tune_params}, {"SERVO_OVERRIDE", check_servo_override}};

json parse(const std::string& raw) {
    return json::parse(raw, nullptr, false);  // false: no exception, returns "discarded" on bad JSON
}

}  // namespace

// ---------- Validator ----------

Result Validator::check_vehicle(const std::string& raw) { return check_vehicle(parse(raw)); }

Result Validator::check_vehicle(const json& data) {
    Result result = check(data, true);
    if (result.ok && (result.msg_type == "telemetry" || result.msg_type == "event" || result.msg_type == "heartbeat"))
        result = check_seq(result);
    return count(result);
}

Result Validator::check_command(const std::string& raw) { return check_command(parse(raw)); }

Result Validator::check_command(const json& data) { return count(check(data, false)); }

std::optional<json> Validator::make_ack(const Result& result) const {
    if (result.ok || !result.cmd_id) return std::nullopt;
    return json{{"type", "ack"}, {"cmd_id", *result.cmd_id}, {"ok", false}, {"reason", result.reason}};
}

void Validator::reset_seq() { last_seq_.clear(); }

// Finds the rules by "type" and runs them
Result Validator::check(const json& data, bool from_vehicle) {
    Result result;
    if (data.is_discarded()) {
        result.reason = reason::BAD_JSON;
        result.detail = "not valid JSON";
        return result;
    }
    if (!data.is_object()) {
        result.reason = reason::BAD_JSON;
        result.detail = "not a JSON object";
        return result;
    }

    if (data.contains("cmd_id") && data["cmd_id"].is_number_integer()) result.cmd_id = data["cmd_id"].get<long long>();
    if (data.contains("type") && data["type"].is_string()) result.msg_type = data["type"].get<std::string>();

    const auto& checks = from_vehicle ? VEHICLE_CHECKS : COMMAND_CHECKS;
    auto found = checks.find(result.msg_type);
    if (found == checks.end()) {
        result.reason = reason::UNKNOWN_TYPE;
        result.detail = "unknown type " + result.msg_type;
        return result;
    }

    Checker checker(data);
    found->second(checker, data);
    if (!checker.ok()) {
        result.reason = checker.reason();
        result.detail = checker.detail();
        return result;
    }
    result.ok = true;
    result.message = data;
    return result;
}

// seq must always go up, counted separately for each source and message type
Result Validator::check_seq(const Result& result) {
    const json& msg = result.message;
    auto key = std::make_pair(msg["source"].get<std::string>(), msg["type"].get<std::string>());
    long long seq = msg["seq"].get<long long>();

    auto last = last_seq_.find(key);
    if (last != last_seq_.end() && seq <= last->second) {
        Result bad;
        bad.msg_type = result.msg_type;
        bad.reason = reason::BAD_SEQ;
        bad.detail = "seq " + std::to_string(seq) + " after " + std::to_string(last->second);
        return bad;
    }
    last_seq_[key] = seq;
    return result;
}

// Updates the accepted and rejected counters
Result Validator::count(const Result& result) {
    if (result.ok) accepted_++;
    else rejected_[result.reason]++;
    return result;
}

}  // namespace sheriff
