// Ground-station server: receives vehicle telemetry, relays UI commands.
// C++ version of server.py — same logic, same message flow.
//
// Crow + nlohmann/json + sqlite3 + schemas.h + validator.h + storage.h
// g++ -std=c++17 -O2 server.cpp validator.cpp storage.cpp -lpthread -lsqlite3 -o sheriff_server

#pragma once

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "crow_all.h"
#include "nlohmann/json.hpp"
#include "schemas.h"
#include "validator.h"
#include "storage.h"

namespace sheriff {

using json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using TimePoint = Clock::time_point;

// ---------- settings ----------

struct Config {
    double link_timeout_s      = 3.0;
    double link_check_s        = 0.25;
    double ping_interval_s     = 2.0;
    double stop_retry_s        = 0.25;
    double ack_timeout_s       = 1.0;
    double cleanup_s           = 30.0;
    int    ui_throttle_every   = 1;
    std::string access_key     = "sheriff2026";
    std::string db_path        = "sheriff.db";
    int    port                = 8000;
};


// ---------- vehicle connection ----------

class VehicleConn {
public:
    void send(const json& data);
    void touch();
    double silence_s() const;

    std::mutex mtx;
    crow::websocket::connection* ws = nullptr;
    bool connected = false;
    bool link_lost = false;

private:
    TimePoint last_seen_ = Clock::now();
};


// ---------- UI client pool ----------

class UIPool {
public:
    void add(crow::websocket::connection* ws);
    void remove(crow::websocket::connection* ws);
    void broadcast(const json& data);
    int count() const;

private:
    mutable std::mutex mtx_;
    std::vector<crow::websocket::connection*> clients_;
};


// ---------- loss counter ----------

class LossCounter {
public:
    void record(const std::string& source, const std::string& msg_type, long long seq);
    double rate() const;
    void reset();

private:
    mutable std::mutex mtx_;
    std::map<std::pair<std::string, std::string>, long long> expected_;
    int received_ = 0;
    int lost_ = 0;
};


// ---------- link monitor ----------

class LinkMonitor {
public:
    LinkMonitor(VehicleConn& vehicle, UIPool& ui, LossCounter& loss,
                const Config& cfg, Storage& storage);
    ~LinkMonitor();

    void start();
    void stop();

    json link_msg(const std::string& status) const;
    void handle_pong(const json& pong);
    std::optional<double> rtt_ms() const;

    void mark_outage();
    void mark_restored(double t);

private:
    void heartbeat_loop();
    void ping_loop();

    VehicleConn& vehicle_;
    UIPool& ui_;
    LossCounter& loss_;
    const Config& cfg_;
    Storage& storage_;

    std::atomic<bool> running_{false};
    std::thread heartbeat_thread_;
    std::thread ping_thread_;

    mutable std::mutex ping_mtx_;
    long long ping_id_ = 0;
    TimePoint ping_time_;
    std::optional<double> rtt_ms_;
};


// ---------- pending command info ----------

struct PendingCmd {
    json data;
    TimePoint sent_at;
    bool acked = false;
};


// ---------- command handler ----------

class CommandHandler {
public:
    CommandHandler(VehicleConn& vehicle, UIPool& ui, const Config& cfg);
    ~CommandHandler();

    void send(const json& cmd_data);
    void handle_ack(const json& ack);
    std::vector<json> cancel_all();
    void resend_stop(const json& stop_data);
    void cleanup();

    std::mutex mtx;
    std::map<long long, PendingCmd> pending;

private:
    void retry_stop(long long cmd_id, json data);
    void ack_timeout(long long cmd_id);

    VehicleConn& vehicle_;
    UIPool& ui_;
    const Config& cfg_;

    std::mutex threads_mtx_;
    std::vector<std::thread> bg_threads_;
    std::atomic<bool> stopping_{false};
};


// ---------- phase tracker ----------

class PhaseTracker {
public:
    void update(const std::string& phase, double t);
    json summary() const;

private:
    mutable std::mutex mtx_;
    std::string current_;
    double entered_at_ = 0.0;
    std::map<std::string, double> durations_;
    std::optional<double> mission_start_;
};


// ---------- server state ----------

struct State {
    explicit State(const Config& cfg);

    Config cfg;
    Validator validator;
    VehicleConn vehicle;
    UIPool ui;
    LossCounter loss;
    Storage storage;
    LinkMonitor monitor;
    CommandHandler commands;
    PhaseTracker phases;

    std::mutex tel_mtx;
    json last_telemetry;
    std::atomic<int> telemetry_count{0};

    std::thread cleanup_thread;
    std::atomic<bool> running{true};
    void cleanup_loop();

    void update_mission(const std::string& action, bool ok);
};


// ---------- server entry point ----------

void run_server(const Config& cfg = Config{});
bool is_local(const std::string& ip);

}  // namespace sheriff
