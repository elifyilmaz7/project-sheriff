// Vehicle-side WebSocket link (Raspberry Pi): sends telemetry/events/heartbeat, relays commands.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "nlohmann/json.hpp"
#include "validator.h"

namespace sheriff {

// Default connection and timing settings
inline constexpr const char* DEFAULT_SERVER_URL = "ws://127.0.0.1:8000/ws/vehicle";
inline constexpr double DEFAULT_TELEMETRY_HZ = 30.0;   // 20-30 Hz per spec
inline constexpr double HEARTBEAT_INTERVAL_S = 1.0;    // 1 Hz heartbeat
inline constexpr double BACKOFF_INITIAL_S = 1.0;       // reconnect backoff: 1s, 2s, 4s...
inline constexpr double BACKOFF_MAX_S = 16.0;
inline constexpr size_t MAX_EVENT_BUFFER = 200;        // bounded queue for offline events
inline constexpr size_t MAX_ACK_CACHE = 256;           // recent cmd_ids for duplicate-safe STOP
inline constexpr double DUPLICATE_WINDOW_S = 2.0;      // the same command after this time is a new command

using SnapshotProvider = std::function<json()>;

struct CommandOutcome {
    bool ok = false;
    std::optional<std::string> reason;
};

using CommandCallback = std::function<CommandOutcome(const json&)>;

struct VehicleLinkConfig {
    std::string server_url = DEFAULT_SERVER_URL;
    std::string access_key;  // if empty, falls back to SHERIFF_KEY env var
    double telemetry_hz = DEFAULT_TELEMETRY_HZ;
    std::string source = "sheriff";
    size_t max_event_buffer = MAX_EVENT_BUFFER;
};

struct VehicleLinkStats {
    uint64_t telemetry_sent = 0;
    uint64_t events_sent = 0;
    uint64_t events_dropped = 0;
    uint64_t heartbeats_sent = 0;
    uint64_t commands_handled = 0;
    uint64_t reconnects = 0;
};

// Persistent WebSocket client running on the SHERIFF Raspberry Pi
class VehicleLink {
public:
    VehicleLink(SnapshotProvider get_ctrl,
                SnapshotProvider get_ip,
                SnapshotProvider get_hw,
                CommandCallback on_command,
                VehicleLinkConfig config = {});
    ~VehicleLink();

    VehicleLink(const VehicleLink&) = delete;
    VehicleLink& operator=(const VehicleLink&) = delete;

    bool connected() const { return connected_.load(); }

    // Seconds since the last message from the server (it pings every 2 s). Shows a dead Wi-Fi
    // link even while the socket still looks open.
    double seconds_since_rx() const;
    VehicleLinkStats stats() const;

    // Queue a mission event for immediate sending (buffered if offline)
    void push_event(const std::string& event,
                    const std::string& phase,
                    std::optional<double> t = std::nullopt,
                    const json& data = nullptr);

    // Assemble one telemetry packet from Control + IP + HW snapshots
    std::optional<json> build_telemetry();

    // Process one raw JSON message from the server and emit any reply via send_fn
    void handle_incoming(const std::string& raw, const std::function<void(const json&)>& send_fn);

    // Blocking main loop with automatic exponential-backoff reconnect
    void run();

    // Signal the link to stop cleanly (thread-safe)
    void stop();

private:
    struct AckCacheEntry {
        long long cmd_id = 0;
        json cmd;
        json ack;
        std::chrono::steady_clock::time_point executed_at;
    };

    long long next_seq(const std::string& msg_type);
    double mission_time(const json& hw) const;
    void cache_ack(long long cmd_id, const json& cmd, const json& ack, bool clear_existing = false);
    bool sleep_while(double seconds, const std::function<bool()>& keep_waiting);

    SnapshotProvider get_ctrl_;
    SnapshotProvider get_ip_;
    SnapshotProvider get_hw_;
    CommandCallback on_command_;

    std::string ws_url_;
    double telemetry_period_s_ = 1.0 / DEFAULT_TELEMETRY_HZ;
    std::string source_;
    size_t max_event_buffer_ = MAX_EVENT_BUFFER;

    Validator validator_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> connected_{false};
    std::chrono::steady_clock::time_point start_time_;
    std::atomic<long long> last_rx_ms_{-1};

    // Separate monotonic sequence counters per message type
    mutable std::mutex seq_mutex_;
    long long seq_telemetry_ = 0;
    long long seq_event_ = 0;
    long long seq_heartbeat_ = 0;

    // Bounded offline buffer for mission events
    std::mutex event_mutex_;
    std::condition_variable event_cv_;
    std::deque<json> event_buffer_;

    // Interruptible wait for stop() and reconnect backoff
    std::mutex state_mutex_;
    std::condition_variable state_cv_;

    // LRU cache: cmd_id -> (command, ack) for duplicate-safe STOP handling
    std::mutex ack_cache_mutex_;
    std::list<AckCacheEntry> ack_cache_list_;
    std::unordered_map<long long, std::list<AckCacheEntry>::iterator> ack_cache_map_;

    // Diagnostics counters
    mutable std::mutex stats_mutex_;
    VehicleLinkStats stats_;

    // Active socket fd for immediate wakeup on stop()
    std::atomic<int> active_fd_{-1};
};

}  // namespace sheriff
