// Saves missions, telemetry and events to SQLite, gives mission summaries and replays old missions.
//
// Writing goes through two queues so the server loop never waits for the disk:
//   - telemetry queue has a size limit; when full the oldest telemetry is dropped
//   - event queue has no limit; events are never dropped
// A background thread writes the queues to SQLite in batches.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"

struct sqlite3;

namespace sheriff {

using json = nlohmann::json;

inline constexpr double STORAGE_GAP_S = 1.0;  // telemetry gap longer than this is an outage, not phase time

class Storage {
public:
    explicit Storage(std::string path = "sheriff.db",
                     size_t tel_max = 5000,
                     size_t batch = 500,
                     double flush_s = 0.1);
    ~Storage();

    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;

    // ---------- start / stop ----------

    // Opens the database, creates tables, marks crashed RUNNING missions as INTERRUPTED, starts writer thread
    void start();

    // Ends any running mission as INTERRUPTED, flushes queues, stops writer thread and closes the database
    void stop();

    // ---------- missions ----------

    // Starts a new mission and returns its id (throws std::runtime_error if one is already running)
    long long start_mission(const std::optional<std::string>& name = std::nullopt);

    // Ends the running mission; flushes all queued data first. Returns mission id or nullopt if none running.
    std::optional<long long> end_mission(const std::string& status = "DONE");

    std::optional<long long> mission_id() const;
    bool outage_open() const;

    // ---------- putting messages in the queues (never blocks on disk) ----------

    // Queues a telemetry message; ignored if no mission is running
    void put_telemetry(const json& msg);

    // Queues an event; events are always kept, even with no mission running
    void put_event(const json& msg);

    // Marks a link outage ("LINK_LOST" or "CONNECTED") in the events table
    void mark_link(const std::string& status,
                   std::optional<double> t,
                   double loss_rate,
                   std::optional<double> rtt_ms);

    // Convenience overload using the last seen vehicle time (matches server.cpp TODO)
    void mark_link(const std::string& status,
                   double loss_rate = 0.0,
                   std::optional<double> rtt_ms = std::nullopt);

    // Writes everything currently in the queues to SQLite
    void flush();

    // Diagnostics counters as JSON
    json stats() const;

    // ---------- reading ----------

    // All missions, newest first (includes telemetry_count and event_count)
    json list_missions();

    // True if a mission with this id exists
    bool mission_exists(long long mission_id);

    // Summary of one mission: duration, loss, time per phase, event counts, battery
    std::optional<json> mission_summary(long long mission_id);

    // Replays a mission's telemetry and events in time order, calling on_msg for each.
    // speed = 1.0 real time, 2.0 twice as fast, nullopt no waiting.
    // on_msg may return false to stop replay early.
    void replay(long long mission_id,
                const std::function<bool(const json&)>& on_msg,
                std::optional<double> speed = 1.0,
                std::optional<double> max_gap = 2.0);

private:
    struct TelRow {
        long long mission_id = 0;
        double recv_ts = 0.0;
        std::optional<std::string> source;
        std::optional<long long> seq;
        std::optional<double> t;
        std::optional<std::string> phase;
        std::string payload;
    };

    struct EvtRow {
        std::optional<long long> mission_id;
        double recv_ts = 0.0;
        std::optional<std::string> source;
        std::optional<long long> seq;
        std::optional<double> t;
        std::optional<std::string> event;
        std::optional<std::string> phase;
        std::string payload;
    };

    void writer_loop();
    void write_batch(std::optional<size_t> limit);
    void note_t_locked(const json& msg);
    void exec_sql(const char* sql);

    std::string path_;
    size_t tel_max_;
    size_t batch_;
    double flush_s_;

    sqlite3* db_ = nullptr;
    std::mutex db_mtx_;

    mutable std::mutex q_mtx_;
    std::condition_variable wake_cv_;
    std::deque<TelRow> tel_q_;
    std::deque<EvtRow> evt_q_;

    std::optional<long long> mission_id_;
    long long dropped_tel_ = 0;
    long long ignored_tel_ = 0;
    long long write_errors_ = 0;
    std::optional<double> last_t_;
    bool outage_open_ = false;

    std::atomic<bool> closing_{false};
    std::thread writer_thread_;
};

}  // namespace sheriff
