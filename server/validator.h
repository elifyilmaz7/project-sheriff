// Checks incoming messages with the rules in schemas.h.
// Bad messages are rejected with a reason and counted.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <utility>

#include "nlohmann/json.hpp"

namespace sheriff {

using json = nlohmann::json;

// Outcome of a check: ok or not, the message, and the reason if rejected
struct Result {
    bool ok = false;
    std::string msg_type;              // "telemetry", "COMMAND", ... (empty if unknown)
    std::string reason;                // empty when ok
    std::string detail;                // human readable explanation
    std::optional<long long> cmd_id;   // set when the message carried an integer cmd_id
    json message;                      // the parsed message when ok
};

// Checks messages from the vehicle and commands from the UI
class Validator {
public:
    // Checks a message coming from the vehicle, including its seq
    Result check_vehicle(const std::string& raw);
    Result check_vehicle(const json& data);

    // Checks a command coming from the UI
    Result check_command(const std::string& raw);
    Result check_command(const json& data);

    // Builds the ack for a rejected command; nothing if it was ok or had no cmd_id
    std::optional<json> make_ack(const Result& result) const;

    // Call when the vehicle reconnects: its seq numbers start again
    void reset_seq();

    int accepted() const { return accepted_; }
    const std::map<std::string, int>& rejected() const { return rejected_; }

private:
    Result check(const json& data, bool from_vehicle);
    Result check_seq(const Result& result);
    Result count(const Result& result);

    std::map<std::pair<std::string, std::string>, long long> last_seq_;  // (source, type) -> last seq
    int accepted_ = 0;
    std::map<std::string, int> rejected_;  // reason -> count
};

}  // namespace sheriff
