// Saves missions, telemetry and events to SQLite, gives mission summaries and replays old missions.
//
// Writing goes through two queues so the server never waits for the disk:
//   - the telemetry queue has a size limit; when it is full the OLDEST telemetry is dropped
//   - the event queue has no limit; events are never dropped
// A background thread writes the queues to the database in batches.
//
// All public functions are thread safe, so they can be called from any server thread.
#pragma once

#include <condition_variable>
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

// A telemetry gap longer than this (seconds of vehicle time) is an outage, not phase time
constexpr double GAP_S = 1.0;

struct StorageOptions {
    std::size_t tel_max = 5000;  // telemetry queue size
    std::size_t batch = 500;     // max telemetry rows per write
    int flush_ms = 100;          // the writer wakes up at least this often
    int busy_ms = 5000;          // how long SQLite waits for a locked database
};

// One message of a replay, in time order
struct ReplayItem {
    std::optional<double> t;  // vehicle time (link marks carry the time of the mark)
    json message;             // the original message
};

class Storage {
public:
    explicit Storage(std::string path, StorageOptions options = {});
    // Same, with the numbers given one by one (flush_s in seconds)
    Storage(std::string path, std::size_t tel_max, std::size_t batch = 500, double flush_s = 0.1);
    ~Storage();
    Storage(const Storage&) = delete;
    Storage& operator=(const Storage&) = delete;

    // Opens the database, creates the tables and starts the writer thread.
    // A mission still RUNNING from last time means the program crashed: it is marked INTERRUPTED.
    void start();
    // Writes everything left in the queues, then closes the database (a running mission -> INTERRUPTED)
    void stop();

    // ---------- missions ----------
    // Starts a new mission and returns its id; throws std::runtime_error if one is running
    long long start_mission(const std::string& name = "");
    // Ends the running mission after all its data is written; nothing if no mission is running
    std::optional<long long> end_mission(const std::string& status = "DONE");
    std::optional<long long> mission_id() const;

    // ---------- putting messages in the queues (never blocks on the disk) ----------
    // Telemetry is only kept while a mission is running
    void put_telemetry(const json& msg);
    // Events are always kept, also with no mission running (mission_id is then NULL)
    void put_event(const json& msg);
    // Marks a link outage (document 4.3). status: "LINK_LOST" or "CONNECTED".
    // Safe to call twice: a second LINK_LOST during the same outage is ignored.
    // t: vehicle time of the mark (call with the first fresh message's t for CONNECTED).
    void mark_link(const std::string& status, std::optional<double> t, double loss_rate,
                   std::optional<double> rtt_ms);
    // Same, placed at the newest vehicle time seen (what the link monitor uses for LINK_LOST)
    void mark_link(const std::string& status, double loss_rate = 0.0, std::optional<double> rtt_ms = std::nullopt);
    bool outage_open() const;

    // Waits until everything queued so far is written; false if it did not finish in time
    bool flush(int timeout_ms = 10000);
    // For tests and maintenance: a paused writer leaves the queues alone
    void set_writer_paused(bool paused);

    // Numbers the server can show or log
    json stats() const;

    // ---------- reading ----------
    json list_missions();                                // newest first
    bool mission_exists(long long mission_id);
    std::optional<json> mission_summary(long long mission_id);
    std::vector<ReplayItem> replay_items(long long mission_id);  // telemetry, events, link marks in time order
    // Calls on_msg with each recorded message in time order; stops when on_msg returns false.
    // speed: 1 real time, 2 twice as fast, nothing (or 0) no waiting. max_gap: longest wait for one gap.
    // (The same as History::replay, for code that has a Storage but no History.)
    void replay(long long mission_id, const std::function<bool(const json&)>& on_msg,
                std::optional<double> speed = 1.0, std::optional<double> max_gap = 2.0);

private:
    struct TelRow {
        long long mission_id;
        double recv_ts;
        json msg;
    };
    struct EvtRow {
        std::optional<long long> mission_id;
        double recv_ts;
        std::string source;
        std::optional<long long> seq;
        std::optional<double> t;
        std::string event;
        std::optional<std::string> phase;
        std::string payload;
    };

    void writer_loop();
    bool write_batch(std::size_t limit);  // false if the database write failed
    void note_t(const json& msg);
    void exec(sqlite3* db, const std::string& sql);

    std::string path_;
    StorageOptions opt_;
    sqlite3* wdb_ = nullptr;  // used only by the writer thread
    sqlite3* rdb_ = nullptr;  // used by the callers (missions table and reading), guarded by db_mutex_
    std::mutex db_mutex_;

    mutable std::mutex mutex_;  // guards everything below
    std::condition_variable wake_;
    std::condition_variable drained_;
    std::deque<TelRow> tel_q_;
    std::deque<EvtRow> evt_q_;
    bool writing_ = false;
    std::size_t inflight_tel_ = 0;  // rows being written right now (still counted as queued)
    std::size_t inflight_evt_ = 0;
    bool paused_ = false;
    bool closing_ = false;
    std::optional<long long> mission_id_;
    std::optional<double> last_t_;
    bool outage_open_ = false;
    long long dropped_tel_ = 0;
    long long ignored_tel_ = 0;
    long long write_errors_ = 0;
    std::thread writer_;
};

}  // namespace sheriff
