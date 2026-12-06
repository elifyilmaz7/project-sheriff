// Small command-line front end for the validator, used by the Python tests
// (and handy for trying messages by hand).
//
// Reads one line at a time from the keyboard / stdin:
//   vehicle <json>   check a message from the vehicle
//   command <json>   check a command from the UI
//   reset            the vehicle reconnected, seq numbers start again
//   counts           print accepted and rejected counters
//   quit
// Prints one JSON line per input line.
#include <iostream>
#include <string>

#include "validator.h"

using sheriff::json;

int main() {
    sheriff::Validator validator;
    std::string line;

    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();  // Windows line endings

        std::string word = line.substr(0, line.find(' '));
        std::string rest = line.size() > word.size() ? line.substr(word.size() + 1) : "";

        if (word == "quit") break;

        if (word == "reset") {
            validator.reset_seq();
            std::cout << json{{"ok", true}}.dump() << std::endl;
        } else if (word == "counts") {
            std::cout << json{{"accepted", validator.accepted()}, {"rejected", validator.rejected()}}.dump() << std::endl;
        } else if (word == "vehicle" || word == "command") {
            sheriff::Result r = word == "vehicle" ? validator.check_vehicle(rest) : validator.check_command(rest);
            json out = {{"ok", r.ok}, {"type", r.msg_type}, {"reason", r.reason}, {"detail", r.detail}};
            auto ack = validator.make_ack(r);
            out["ack"] = ack ? *ack : json(nullptr);
            std::cout << out.dump() << std::endl;
        } else {
            std::cout << json{{"error", "use: vehicle <json> | command <json> | reset | counts | quit"}}.dump()
                      << std::endl;
        }
    }
    return 0;
}
