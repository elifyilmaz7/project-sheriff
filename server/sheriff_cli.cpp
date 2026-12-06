// Command line tool for Storage, History and Validator: one JSON command per line on stdin,
// one JSON answer per line on stdout. The Python tests use it to test the C++ code, and it is
// handy for looking into a mission database by hand.
//
//   sheriff_cli
//   {"cmd": "open", "path": "sheriff.db"}
//   {"cmd": "list"}
//   {"cmd": "get", "path": "/missions/1"}
//   {"cmd": "quit"}
//
// Commands (every answer has "ok": true/false, and "error" when false):
//   open {path, tel_max?, batch?, flush_ms?, busy_ms?}   close
//   start_mission {name?}   end_mission {status?}   mark_link {status, t?, loss_rate?, rtt_ms?}
//   put_telemetry {msg}   put_event {msg}   put_many {kind: "telemetry"|"event", msgs: [...]}
//   flush {timeout_ms?}   pause_writer {paused}   stats
//   list   summary {id}   exists {id}   get {path}   replay {id, speed?, max_gap?}   replay_open {uri, key}
//   validate_vehicle {raw | msg}   validate_command {raw | msg}   reset_seq   validator_counts
//   ingest {raw}     (what the server does with a vehicle message: validate, then store)
//   quit
#include <chrono>
#include <iostream>
#include <memory>
#include <string>

#include "history.h"
#include "storage.h"
#include "validator.h"

using namespace sheriff;

namespace {

json result_json(const Result& r) {
    return {{"ok", r.ok},
            {"msg_type", r.msg_type},
            {"reason", r.reason.empty() ? json(nullptr) : json(r.reason)},
            {"detail", r.detail},
            {"cmd_id", r.cmd_id ? json(*r.cmd_id) : json(nullptr)}};
}

// The text to validate: "raw" as it is, or "msg" turned into JSON text
std::string raw_of(const json& c) { return c.contains("raw") ? c.at("raw").get<std::string>() : c.at("msg").dump(); }

}  // namespace

int main() {
    std::ios::sync_with_stdio(false);
    std::unique_ptr<Storage> storage;
    std::unique_ptr<History> history;
    Validator validator;

    auto need = [&]() -> Storage& {
        if (!storage) throw std::runtime_error("no database open, send open first");
        return *storage;
    };

    std::string line;
    while (std::getline(std::cin, line)) {
        if (line.empty() || line == "\r") continue;
        json answer = {{"ok", true}};
        try {
            json c = json::parse(line);
            std::string cmd = c.value("cmd", "");

            if (cmd == "quit") {
                break;
            } else if (cmd == "open") {
                StorageOptions o;
                o.tel_max = c.value("tel_max", o.tel_max);
                o.batch = c.value("batch", o.batch);
                o.flush_ms = c.value("flush_ms", o.flush_ms);
                o.busy_ms = c.value("busy_ms", o.busy_ms);
                history.reset();
                storage = std::make_unique<Storage>(c.at("path").get<std::string>(), o);
                storage->start();
                history = std::make_unique<History>(*storage);
            } else if (cmd == "close") {
                history.reset();
                if (storage) storage->stop();
                storage.reset();
            } else if (cmd == "start_mission") {
                answer["mission_id"] = need().start_mission(c.value("name", ""));
            } else if (cmd == "end_mission") {
                auto id = need().end_mission(c.value("status", "DONE"));
                answer["mission_id"] = id ? json(*id) : json(nullptr);
            } else if (cmd == "put_telemetry") {
                need().put_telemetry(c.at("msg"));
            } else if (cmd == "put_event") {
                need().put_event(c.at("msg"));
            } else if (cmd == "put_many") {
                bool tel = c.at("kind") == "telemetry";
                for (const json& m : c.at("msgs")) tel ? need().put_telemetry(m) : need().put_event(m);
                answer["count"] = c.at("msgs").size();
            } else if (cmd == "mark_link") {
                std::optional<double> t, rtt;
                if (c.contains("t") && !c["t"].is_null()) t = c["t"].get<double>();
                if (c.contains("rtt_ms") && !c["rtt_ms"].is_null()) rtt = c["rtt_ms"].get<double>();
                need().mark_link(c.at("status").get<std::string>(), t, c.value("loss_rate", 0.0), rtt);
            } else if (cmd == "flush") {
                answer["done"] = need().flush(c.value("timeout_ms", 10000));
            } else if (cmd == "pause_writer") {
                need().set_writer_paused(c.at("paused").get<bool>());
            } else if (cmd == "stats") {
                answer["stats"] = need().stats();
            } else if (cmd == "list") {
                answer["missions"] = need().list_missions();
            } else if (cmd == "summary") {
                auto s = need().mission_summary(c.at("id").get<long long>());
                answer["summary"] = s ? *s : json(nullptr);
            } else if (cmd == "exists") {
                answer["exists"] = need().mission_exists(c.at("id").get<long long>());
            } else if (cmd == "get") {
                need();
                HttpAnswer a = history->get(c.at("path").get<std::string>());
                answer["status"] = a.status;
                answer["body"] = a.body;
            } else if (cmd == "replay_open") {
                need();
                ReplayRequest r = history->open_replay(c.at("uri").get<std::string>(), c.at("key").get<std::string>());
                answer["close_code"] = r.close_code;
                answer["reason"] = r.reason;
                answer["mission_id"] = r.mission_id;
                answer["speed"] = r.speed;
            } else if (cmd == "replay") {
                need();
                json messages = json::array();
                double speed = c.contains("speed") && !c["speed"].is_null() ? c["speed"].get<double>() : 0.0;
                auto t0 = std::chrono::steady_clock::now();
                history->replay(c.at("id").get<long long>(), speed, c.value("max_gap", 2.0),
                                [&](const std::string& text) {
                                    messages.push_back(json::parse(text));
                                    return true;
                                });
                answer["messages"] = messages;
                answer["took_s"] = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            } else if (cmd == "validate_vehicle") {
                answer["result"] = result_json(validator.check_vehicle(raw_of(c)));
            } else if (cmd == "validate_command") {
                Result r = validator.check_command(raw_of(c));
                answer["result"] = result_json(r);
                auto ack = validator.make_ack(r);
                answer["ack"] = ack ? *ack : json(nullptr);
            } else if (cmd == "reset_seq") {
                validator.reset_seq();
            } else if (cmd == "validator_counts") {
                answer["accepted"] = validator.accepted();
                answer["rejected"] = validator.rejected();
            } else if (cmd == "ingest") {
                Result r = validator.check_vehicle(c.at("raw").get<std::string>());
                if (r.ok && r.msg_type == "telemetry") need().put_telemetry(r.message);
                if (r.ok && r.msg_type == "event") need().put_event(r.message);
                answer["result"] = result_json(r);
            } else {
                throw std::runtime_error("unknown cmd '" + cmd + "'");
            }
        } catch (const std::exception& e) {
            answer = {{"ok", false}, {"error", e.what()}};
        }
        std::cout << answer.dump() << "\n" << std::flush;
    }
    if (storage) storage->stop();
    return 0;
}
