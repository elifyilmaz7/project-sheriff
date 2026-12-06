#include "storage.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace sheriff {

namespace {

const char* kSchemaSql = R"SQL(
CREATE TABLE IF NOT EXISTS missions (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    name        TEXT,
    started_at  REAL NOT NULL,
    ended_at    REAL,
    status      TEXT NOT NULL,
    dropped_tel INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS telemetry (
    mission_id  INTEGER NOT NULL,
    recv_ts     REAL NOT NULL,
    source      TEXT,
    seq         INTEGER,
    t           REAL,
    phase       TEXT,
    payload     TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS events (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    mission_id  INTEGER,
    recv_ts     REAL NOT NULL,
    source      TEXT,
    seq         INTEGER,
    t           REAL,
    event       TEXT,
    phase       TEXT,
    payload     TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_tel_mission ON telemetry(mission_id, t);
CREATE INDEX IF NOT EXISTS idx_evt_mission ON events(mission_id, t);
)SQL";

double epoch_now() {
    auto now = std::chrono::system_clock::now().time_since_epoch();
    return std::chrono::duration<double>(now).count();
}

double round_dec(double v, int decimals) {
    double factor = std::pow(10.0, decimals);
    double r = std::round(v * factor) / factor;
    return (r == 0.0) ? 0.0 : r;
}

std::optional<std::string> opt_str(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key) || !obj.at(key).is_string()) return std::nullopt;
    return obj.at(key).get<std::string>();
}

std::optional<long long> opt_i64(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key) || !obj.at(key).is_number_integer()) return std::nullopt;
    return obj.at(key).get<long long>();
}

std::optional<double> opt_f64(const json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key) || !obj.at(key).is_number()) return std::nullopt;
    return obj.at(key).get<double>();
}

void bind_opt_str(sqlite3_stmt* stmt, int idx, const std::optional<std::string>& val) {
    if (val) sqlite3_bind_text(stmt, idx, val->c_str(), static_cast<int>(val->size()), SQLITE_TRANSIENT);
    else sqlite3_bind_null(stmt, idx);
}

void bind_opt_i64(sqlite3_stmt* stmt, int idx, const std::optional<long long>& val) {
    if (val) sqlite3_bind_int64(stmt, idx, static_cast<sqlite3_int64>(*val));
    else sqlite3_bind_null(stmt, idx);
}

void bind_opt_f64(sqlite3_stmt* stmt, int idx, const std::optional<double>& val) {
    if (val) sqlite3_bind_double(stmt, idx, *val);
    else sqlite3_bind_null(stmt, idx);
}

json col_text_or_null(sqlite3_stmt* stmt, int col) {
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) return nullptr;
    const unsigned char* s = sqlite3_column_text(stmt, col);
    return s ? json(reinterpret_cast<const char*>(s)) : json(nullptr);
}

json col_double_or_null(sqlite3_stmt* stmt, int col) {
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) return nullptr;
    return sqlite3_column_double(stmt, col);
}

struct StmtGuard {
    sqlite3_stmt* stmt = nullptr;
    ~StmtGuard() {
        if (stmt) sqlite3_finalize(stmt);
    }
};

}  // namespace

Storage::Storage(std::string path, size_t tel_max, size_t batch, double flush_s)
    : path_(std::move(path)),
      tel_max_(std::max<size_t>(1, tel_max)),
      batch_(std::max<size_t>(1, batch)),
      flush_s_(std::max(0.005, flush_s)) {}

Storage::~Storage() {
    if (db_ != nullptr) {
        try {
            stop();
        } catch (...) {
        }
    }
}

void Storage::exec_sql(const char* sql) {
    char* err = nullptr;
    int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &err);
    if (rc != SQLITE_OK) {
        std::string msg = err ? err : sqlite3_errmsg(db_);
        if (err) sqlite3_free(err);
        throw std::runtime_error("SQLite error: " + msg);
    }
}

// ---------- start / stop ----------

void Storage::start() {
    std::lock_guard<std::mutex> lock(db_mtx_);
    if (db_ != nullptr) return;

    if (sqlite3_open(path_.c_str(), &db_) != SQLITE_OK) {
        std::string msg = db_ ? sqlite3_errmsg(db_) : "failed to open sqlite3";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        throw std::runtime_error("SQLite open failed: " + msg);
    }

    sqlite3_busy_timeout(db_, 5000);
    exec_sql("PRAGMA journal_mode=WAL;");
    exec_sql("PRAGMA synchronous=NORMAL;");
    exec_sql(kSchemaSql);

    // Any mission still RUNNING means the server crashed last time
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "UPDATE missions SET status='INTERRUPTED', ended_at=? WHERE status='RUNNING'",
                           -1, &sg.stmt, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db_));
    }
    sqlite3_bind_double(sg.stmt, 1, epoch_now());
    if (sqlite3_step(sg.stmt) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db_));
    }

    closing_.store(false);
    writer_thread_ = std::thread(&Storage::writer_loop, this);
}

void Storage::stop() {
    if (mission_id().has_value()) {
        end_mission("INTERRUPTED");
    }

    closing_.store(true);
    wake_cv_.notify_all();
    if (writer_thread_.joinable()) {
        writer_thread_.join();
    }

    flush();

    std::lock_guard<std::mutex> lock(db_mtx_);
    if (db_ != nullptr) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

// ---------- missions ----------

long long Storage::start_mission(const std::optional<std::string>& name) {
    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        if (mission_id_.has_value()) {
            throw std::runtime_error("mission " + std::to_string(*mission_id_) + " is still running");
        }
    }

    long long new_id = 0;
    {
        std::lock_guard<std::mutex> dl(db_mtx_);
        StmtGuard sg;
        if (sqlite3_prepare_v2(db_, "INSERT INTO missions (name, started_at, status) VALUES (?, ?, 'RUNNING')",
                               -1, &sg.stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db_));
        }
        bind_opt_str(sg.stmt, 1, name);
        sqlite3_bind_double(sg.stmt, 2, epoch_now());
        if (sqlite3_step(sg.stmt) != SQLITE_DONE) {
            throw std::runtime_error(sqlite3_errmsg(db_));
        }
        new_id = static_cast<long long>(sqlite3_last_insert_rowid(db_));
    }

    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        mission_id_ = new_id;
        dropped_tel_ = 0;
        last_t_.reset();
    }
    return new_id;
}

std::optional<long long> Storage::end_mission(const std::string& status) {
    long long mid = 0;
    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        if (!mission_id_.has_value()) return std::nullopt;
        mid = *mission_id_;
        mission_id_.reset();
    }

    flush();

    long long dropped = 0;
    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        dropped = dropped_tel_;
    }

    std::lock_guard<std::mutex> dl(db_mtx_);
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "UPDATE missions SET ended_at=?, status=?, dropped_tel=? WHERE id=?",
                           -1, &sg.stmt, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db_));
    }
    sqlite3_bind_double(sg.stmt, 1, epoch_now());
    sqlite3_bind_text(sg.stmt, 2, status.c_str(), static_cast<int>(status.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(sg.stmt, 3, static_cast<sqlite3_int64>(dropped));
    sqlite3_bind_int64(sg.stmt, 4, static_cast<sqlite3_int64>(mid));
    if (sqlite3_step(sg.stmt) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db_));
    }
    return mid;
}

std::optional<long long> Storage::mission_id() const {
    std::lock_guard<std::mutex> ql(q_mtx_);
    return mission_id_;
}

bool Storage::outage_open() const {
    std::lock_guard<std::mutex> ql(q_mtx_);
    return outage_open_;
}

// ---------- putting messages in the queues (never blocks on disk) ----------

void Storage::note_t_locked(const json& msg) {
    if (auto t = opt_f64(msg, "t")) {
        if (!last_t_.has_value() || *t > *last_t_) last_t_ = *t;
    }
}

void Storage::put_telemetry(const json& msg) {
    bool should_wake = false;
    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        if (!mission_id_.has_value()) {
            ignored_tel_++;
            return;
        }
        note_t_locked(msg);
        if (tel_q_.size() >= tel_max_) {
            tel_q_.pop_front();
            dropped_tel_++;
        }
        TelRow row;
        row.mission_id = *mission_id_;
        row.recv_ts = epoch_now();
        row.source = opt_str(msg, "source");
        row.seq = opt_i64(msg, "seq");
        row.t = opt_f64(msg, "t");
        row.phase = opt_str(msg, "phase");
        row.payload = msg.dump();
        tel_q_.push_back(std::move(row));
        should_wake = (tel_q_.size() >= batch_);
    }
    if (should_wake) wake_cv_.notify_one();
}

void Storage::put_event(const json& msg) {
    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        note_t_locked(msg);
        EvtRow row;
        row.mission_id = mission_id_;
        row.recv_ts = epoch_now();
        row.source = opt_str(msg, "source");
        row.seq = opt_i64(msg, "seq");
        row.t = opt_f64(msg, "t");
        row.event = opt_str(msg, "event");
        row.phase = opt_str(msg, "phase");
        row.payload = msg.dump();
        evt_q_.push_back(std::move(row));
    }
    wake_cv_.notify_one();
}

void Storage::mark_link(const std::string& status,
                        std::optional<double> t,
                        double loss_rate,
                        std::optional<double> rtt_ms) {
    if (status != "LINK_LOST" && status != "CONNECTED") {
        throw std::invalid_argument("unknown link status " + status);
    }

    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        bool is_lost = (status == "LINK_LOST");
        if (is_lost == outage_open_) return;
        outage_open_ = is_lost;

        json msg = {
            {"type", "link"},
            {"status", status},
            {"loss_rate", loss_rate},
            {"rtt_ms", rtt_ms ? json(*rtt_ms) : json(nullptr)},
        };

        EvtRow row;
        row.mission_id = mission_id_;
        row.recv_ts = epoch_now();
        row.source = "server";
        row.seq = std::nullopt;
        row.t = t.has_value() ? t : last_t_;
        row.event = is_lost ? "LINK_LOST" : "LINK_RESTORED";
        row.phase = std::nullopt;
        row.payload = msg.dump();
        evt_q_.push_back(std::move(row));
    }
    wake_cv_.notify_one();
}

void Storage::mark_link(const std::string& status,
                        double loss_rate,
                        std::optional<double> rtt_ms) {
    mark_link(status, std::nullopt, loss_rate, rtt_ms);
}

void Storage::flush() {
    while (true) {
        {
            std::lock_guard<std::mutex> ql(q_mtx_);
            if (tel_q_.empty() && evt_q_.empty()) break;
        }
        write_batch(std::nullopt);
    }
}

json Storage::stats() const {
    std::lock_guard<std::mutex> ql(q_mtx_);
    return json{
        {"mission_id", mission_id_ ? json(*mission_id_) : json(nullptr)},
        {"tel_queue", tel_q_.size()},
        {"evt_queue", evt_q_.size()},
        {"dropped_tel", dropped_tel_},
        {"ignored_tel", ignored_tel_},
        {"write_errors", write_errors_},
    };
}

// ---------- writer ----------

void Storage::writer_loop() {
    auto wait_dur = std::chrono::duration<double>(flush_s_);
    while (!closing_.load()) {
        {
            std::unique_lock<std::mutex> ql(q_mtx_);
            wake_cv_.wait_for(ql, wait_dur, [&] {
                return closing_.load() || !evt_q_.empty() || tel_q_.size() >= batch_;
            });
        }
        try {
            write_batch(batch_);
            while (!closing_.load()) {
                bool more = false;
                {
                    std::lock_guard<std::mutex> ql(q_mtx_);
                    more = (tel_q_.size() >= batch_);
                }
                if (!more) break;
                write_batch(batch_);
            }
        } catch (...) {
            std::lock_guard<std::mutex> ql(q_mtx_);
            write_errors_++;
        }
    }
}

void Storage::write_batch(std::optional<size_t> limit) {
    std::vector<EvtRow> evts;
    std::vector<TelRow> tels;

    {
        std::lock_guard<std::mutex> ql(q_mtx_);
        evts.reserve(evt_q_.size());
        while (!evt_q_.empty()) {
            evts.push_back(std::move(evt_q_.front()));
            evt_q_.pop_front();
        }
        size_t n = limit ? std::min(*limit, tel_q_.size()) : tel_q_.size();
        tels.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            tels.push_back(std::move(tel_q_.front()));
            tel_q_.pop_front();
        }
    }

    if (evts.empty() && tels.empty()) return;

    std::lock_guard<std::mutex> dl(db_mtx_);
    if (db_ == nullptr) return;

    try {
        exec_sql("BEGIN IMMEDIATE;");

        if (!evts.empty()) {
            StmtGuard sg;
            if (sqlite3_prepare_v2(
                    db_,
                    "INSERT INTO events (mission_id, recv_ts, source, seq, t, event, phase, payload)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?, ?)",
                    -1, &sg.stmt, nullptr) != SQLITE_OK) {
                throw std::runtime_error(sqlite3_errmsg(db_));
            }
            for (const auto& e : evts) {
                sqlite3_reset(sg.stmt);
                sqlite3_clear_bindings(sg.stmt);
                bind_opt_i64(sg.stmt, 1, e.mission_id);
                sqlite3_bind_double(sg.stmt, 2, e.recv_ts);
                bind_opt_str(sg.stmt, 3, e.source);
                bind_opt_i64(sg.stmt, 4, e.seq);
                bind_opt_f64(sg.stmt, 5, e.t);
                bind_opt_str(sg.stmt, 6, e.event);
                bind_opt_str(sg.stmt, 7, e.phase);
                sqlite3_bind_text(sg.stmt, 8, e.payload.c_str(), static_cast<int>(e.payload.size()), SQLITE_TRANSIENT);
                if (sqlite3_step(sg.stmt) != SQLITE_DONE) {
                    throw std::runtime_error(sqlite3_errmsg(db_));
                }
            }
        }

        if (!tels.empty()) {
            StmtGuard sg;
            if (sqlite3_prepare_v2(
                    db_,
                    "INSERT INTO telemetry (mission_id, recv_ts, source, seq, t, phase, payload)"
                    " VALUES (?, ?, ?, ?, ?, ?, ?)",
                    -1, &sg.stmt, nullptr) != SQLITE_OK) {
                throw std::runtime_error(sqlite3_errmsg(db_));
            }
            for (const auto& t : tels) {
                sqlite3_reset(sg.stmt);
                sqlite3_clear_bindings(sg.stmt);
                sqlite3_bind_int64(sg.stmt, 1, static_cast<sqlite3_int64>(t.mission_id));
                sqlite3_bind_double(sg.stmt, 2, t.recv_ts);
                bind_opt_str(sg.stmt, 3, t.source);
                bind_opt_i64(sg.stmt, 4, t.seq);
                bind_opt_f64(sg.stmt, 5, t.t);
                bind_opt_str(sg.stmt, 6, t.phase);
                sqlite3_bind_text(sg.stmt, 7, t.payload.c_str(), static_cast<int>(t.payload.size()), SQLITE_TRANSIENT);
                if (sqlite3_step(sg.stmt) != SQLITE_DONE) {
                    throw std::runtime_error(sqlite3_errmsg(db_));
                }
            }
        }

        exec_sql("COMMIT;");
    } catch (...) {
        sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
        // Events must never be lost; put them back at the front
        std::lock_guard<std::mutex> ql(q_mtx_);
        for (auto it = evts.rbegin(); it != evts.rend(); ++it) {
            evt_q_.push_front(std::move(*it));
        }
        throw;
    }
}

// ---------- reading ----------

json Storage::list_missions() {
    std::lock_guard<std::mutex> dl(db_mtx_);
    StmtGuard sg;
    const char* sql =
        "SELECT m.id, m.name, m.started_at, m.ended_at, m.status, m.dropped_tel,"
        " (SELECT COUNT(*) FROM telemetry WHERE mission_id=m.id) AS telemetry_count,"
        " (SELECT COUNT(*) FROM events WHERE mission_id=m.id) AS event_count"
        " FROM missions m ORDER BY m.id DESC";
    if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db_));
    }

    json rows = json::array();
    while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
        rows.push_back(json{
            {"id", static_cast<long long>(sqlite3_column_int64(sg.stmt, 0))},
            {"name", col_text_or_null(sg.stmt, 1)},
            {"started_at", sqlite3_column_double(sg.stmt, 2)},
            {"ended_at", col_double_or_null(sg.stmt, 3)},
            {"status", col_text_or_null(sg.stmt, 4)},
            {"dropped_tel", static_cast<long long>(sqlite3_column_int64(sg.stmt, 5))},
            {"telemetry_count", static_cast<long long>(sqlite3_column_int64(sg.stmt, 6))},
            {"event_count", static_cast<long long>(sqlite3_column_int64(sg.stmt, 7))},
        });
    }
    return rows;
}

bool Storage::mission_exists(long long mission_id) {
    std::lock_guard<std::mutex> dl(db_mtx_);
    StmtGuard sg;
    if (sqlite3_prepare_v2(db_, "SELECT 1 FROM missions WHERE id=?", -1, &sg.stmt, nullptr) != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db_));
    }
    sqlite3_bind_int64(sg.stmt, 1, static_cast<sqlite3_int64>(mission_id));
    return sqlite3_step(sg.stmt) == SQLITE_ROW;
}

std::optional<json> Storage::mission_summary(long long mission_id) {
    std::lock_guard<std::mutex> dl(db_mtx_);

    json name = nullptr;
    double started_at = 0.0;
    std::optional<double> ended_at;
    std::string status;
    long long dropped_tel = 0;

    {
        StmtGuard sg;
        if (sqlite3_prepare_v2(db_, "SELECT name, started_at, ended_at, status, dropped_tel FROM missions WHERE id=?",
                               -1, &sg.stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db_));
        }
        sqlite3_bind_int64(sg.stmt, 1, static_cast<sqlite3_int64>(mission_id));
        if (sqlite3_step(sg.stmt) != SQLITE_ROW) return std::nullopt;

        name = col_text_or_null(sg.stmt, 0);
        started_at = sqlite3_column_double(sg.stmt, 1);
        if (sqlite3_column_type(sg.stmt, 2) != SQLITE_NULL) ended_at = sqlite3_column_double(sg.stmt, 2);
        const unsigned char* st = sqlite3_column_text(sg.stmt, 3);
        status = st ? reinterpret_cast<const char*>(st) : "";
        dropped_tel = static_cast<long long>(sqlite3_column_int64(sg.stmt, 4));
    }

    double end_ts = ended_at.value_or(epoch_now());
    json summary = {
        {"mission_id", mission_id},
        {"name", name},
        {"status", status},
        {"started_at", started_at},
        {"ended_at", ended_at ? json(*ended_at) : json(nullptr)},
        {"duration_s", round_dec(end_ts - started_at, 3)},
        {"dropped_by_storage", dropped_tel},
    };

    // --- Telemetry rows (arrival order = ORDER BY rowid) ---
    struct TelRec {
        long long rid = 0;
        std::optional<long long> seq;
        double t = 0.0;
        bool has_t = false;
        std::string phase;
        std::string payload;
    };
    std::vector<TelRec> tels;
    {
        StmtGuard sg;
        if (sqlite3_prepare_v2(db_,
                               "SELECT rowid AS rid, seq, t, phase, payload FROM telemetry WHERE mission_id=? ORDER BY rowid",
                               -1, &sg.stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db_));
        }
        sqlite3_bind_int64(sg.stmt, 1, static_cast<sqlite3_int64>(mission_id));
        while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
            TelRec r;
            r.rid = static_cast<long long>(sqlite3_column_int64(sg.stmt, 0));
            if (sqlite3_column_type(sg.stmt, 1) != SQLITE_NULL)
                r.seq = static_cast<long long>(sqlite3_column_int64(sg.stmt, 1));
            if (sqlite3_column_type(sg.stmt, 2) != SQLITE_NULL) {
                r.t = sqlite3_column_double(sg.stmt, 2);
                r.has_t = true;
            }
            const unsigned char* ph = sqlite3_column_text(sg.stmt, 3);
            if (ph) r.phase = reinterpret_cast<const char*>(ph);
            const unsigned char* pl = sqlite3_column_text(sg.stmt, 4);
            if (pl) r.payload = reinterpret_cast<const char*>(pl);
            tels.push_back(std::move(r));
        }
    }

    std::optional<double> first_t;
    std::optional<double> last_t;

    summary["telemetry_count"] = tels.size();
    if (tels.empty()) {
        summary["rate_hz"] = 0.0;
        summary["missing_seq"] = 0;
        summary["reconnects"] = 0;
        summary["link_loss_rate"] = 0.0;
        summary["phase_time_s"] = json::object();
        summary["final_phase"] = nullptr;
        summary["battery_v"] = json::object();
    } else {
        // seq gaps in arrival order; seq going down means vehicle reconnected
        long long missing = 0;
        long long reconnects = 0;
        std::optional<long long> prev_seq;
        for (const auto& r : tels) {
            if (r.seq.has_value()) {
                if (prev_seq.has_value()) {
                    long long d = *r.seq - *prev_seq;
                    if (d > 1) missing += (d - 1);
                    else if (d <= 0) reconnects++;
                }
                prev_seq = r.seq;
            }
        }
        long long link_missing = std::max<long long>(0, missing - dropped_tel);
        long long expected = static_cast<long long>(tels.size()) + missing;
        summary["missing_seq"] = missing;
        summary["reconnects"] = reconnects;
        summary["link_loss_rate"] = expected > 0 ? round_dec(static_cast<double>(link_missing) / expected, 4) : 0.0;

        // Sort by (t, rid) for phase durations, rate, final phase and battery
        std::vector<size_t> order(tels.size());
        for (size_t i = 0; i < tels.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            if (tels[a].has_t != tels[b].has_t) return tels[a].has_t;
            if (tels[a].t != tels[b].t) return tels[a].t < tels[b].t;
            return tels[a].rid < tels[b].rid;
        });

        for (size_t idx : order) {
            if (tels[idx].has_t) {
                if (!first_t || tels[idx].t < *first_t) first_t = tels[idx].t;
                if (!last_t || tels[idx].t > *last_t) last_t = tels[idx].t;
            }
        }

        std::map<std::string, double> phase_time;
        double covered = 0.0;
        for (size_t i = 0; i < order.size(); ++i) {
            const auto& cur = tels[order[i]];
            double dt = 0.0;
            if (i + 1 < order.size() && cur.has_t && tels[order[i + 1]].has_t) {
                double diff = tels[order[i + 1]].t - cur.t;
                if (diff <= STORAGE_GAP_S) dt = diff;
            }
            phase_time[cur.phase] += dt;
            covered += dt;
        }

        json phase_json = json::object();
        for (const auto& [p, v] : phase_time) phase_json[p] = round_dec(v, 3);
        summary["phase_time_s"] = phase_json;
        summary["rate_hz"] = (covered > 0.0) ? round_dec(static_cast<double>(tels.size() - 1) / covered, 2) : 0.0;
        summary["final_phase"] = tels[order.back()].phase;

        // Battery start / end / min in time order
        std::optional<double> bat_start, bat_end, bat_min;
        for (size_t idx : order) {
            json p = json::parse(tels[idx].payload, nullptr, false);
            if (!p.is_discarded() && p.contains("battery_v") && p.at("battery_v").is_number()) {
                double b = p.at("battery_v").get<double>();
                if (!bat_start) bat_start = b;
                bat_end = b;
                if (!bat_min || b < *bat_min) bat_min = b;
            }
        }
        if (bat_start && bat_end && bat_min) {
            summary["battery_v"] = {{"start", *bat_start}, {"end", *bat_end}, {"min", *bat_min}};
        } else {
            summary["battery_v"] = json::object();
        }
    }

    // --- Event rows ---
    struct EvtRec {
        std::string source;
        std::string event;
        std::optional<double> t;
    };
    std::vector<EvtRec> evts;
    {
        StmtGuard sg;
        if (sqlite3_prepare_v2(db_, "SELECT source, event, t FROM events WHERE mission_id=? ORDER BY t, id",
                               -1, &sg.stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db_));
        }
        sqlite3_bind_int64(sg.stmt, 1, static_cast<sqlite3_int64>(mission_id));
        while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
            EvtRec e;
            const unsigned char* s = sqlite3_column_text(sg.stmt, 0);
            if (s) e.source = reinterpret_cast<const char*>(s);
            const unsigned char* ev = sqlite3_column_text(sg.stmt, 1);
            if (ev) e.event = reinterpret_cast<const char*>(ev);
            if (sqlite3_column_type(sg.stmt, 2) != SQLITE_NULL) e.t = sqlite3_column_double(sg.stmt, 2);
            evts.push_back(std::move(e));
        }
    }

    std::map<std::string, int> counts;
    std::optional<double> found_t;
    std::optional<double> capture_t;
    std::optional<double> first_veh_evt_t;

    std::vector<std::pair<std::optional<double>, std::optional<double>>> outages;
    std::optional<double> lost_at;
    bool in_outage = false;

    for (const auto& e : evts) {
        if (e.source == "server") {
            if (e.event == "LINK_LOST" && !in_outage) {
                lost_at = e.t;
                in_outage = true;
            } else if (e.event == "LINK_RESTORED" && in_outage) {
                outages.emplace_back(lost_at, e.t);
                lost_at.reset();
                in_outage = false;
            }
        } else {
            counts[e.event]++;
            if (!first_veh_evt_t && e.t) first_veh_evt_t = e.t;
            if (e.event == "TARGET_FOUND" && !found_t && e.t) found_t = e.t;
            if (e.event == "CAPTURE_LOGGED" && !capture_t && e.t) capture_t = e.t;
        }
    }
    if (in_outage) {
        outages.emplace_back(lost_at, last_t);
    }

    std::optional<double> start_t = first_t.has_value() ? first_t : first_veh_evt_t;
    auto span = [](const std::optional<double>& a, const std::optional<double>& b) -> json {
        if (!a || !b) return nullptr;
        return round_dec(*b - *a, 3);
    };

    double total_outage_s = 0.0;
    for (const auto& [a, b] : outages) {
        if (a && b) total_outage_s += round_dec(*b - *a, 3);
    }

    json counts_json = json::object();
    for (const auto& [k, v] : counts) counts_json[k] = v;

    summary["events"] = counts_json;
    summary["captures"] = counts.count("CAPTURE_LOGGED") ? counts.at("CAPTURE_LOGGED") : 0;
    summary["target_losses"] = counts.count("TARGET_LOST") ? counts.at("TARGET_LOST") : 0;
    summary["capture_time_s"] = span(start_t, capture_t);
    summary["pursuit_to_capture_s"] = span(found_t, capture_t);
    summary["link_outages"] = outages.size();
    summary["link_outage_s"] = round_dec(total_outage_s, 3);

    return summary;
}

void Storage::replay(long long mission_id,
                     const std::function<bool(const json&)>& on_msg,
                     std::optional<double> speed,
                     std::optional<double> max_gap) {
    struct ReplayItem {
        std::optional<double> t;
        std::string payload;
    };
    std::vector<ReplayItem> items;

    {
        std::lock_guard<std::mutex> dl(db_mtx_);
        StmtGuard sg;
        const char* sql =
            "SELECT t, kind, payload FROM ("
            "  SELECT t, 0 AS kind, rowid AS rid, payload FROM telemetry WHERE mission_id=?"
            "  UNION ALL"
            "  SELECT t, 1 AS kind, id AS rid, payload FROM events WHERE mission_id=?"
            ") ORDER BY t, kind, rid";
        if (sqlite3_prepare_v2(db_, sql, -1, &sg.stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db_));
        }
        sqlite3_bind_int64(sg.stmt, 1, static_cast<sqlite3_int64>(mission_id));
        sqlite3_bind_int64(sg.stmt, 2, static_cast<sqlite3_int64>(mission_id));

        while (sqlite3_step(sg.stmt) == SQLITE_ROW) {
            ReplayItem item;
            if (sqlite3_column_type(sg.stmt, 0) != SQLITE_NULL) item.t = sqlite3_column_double(sg.stmt, 0);
            const unsigned char* pl = sqlite3_column_text(sg.stmt, 2);
            if (pl) item.payload = reinterpret_cast<const char*>(pl);
            items.push_back(std::move(item));
        }
    }

    std::optional<double> prev_t;
    std::chrono::steady_clock::time_point start_tp;
    double due = 0.0;

    for (const auto& item : items) {
        if (speed && *speed > 0.0 && item.t) {
            if (!prev_t) {
                start_tp = std::chrono::steady_clock::now();
            } else {
                double step = std::max((*item.t - *prev_t) / (*speed), 0.0);
                if (max_gap) step = std::min(step, *max_gap);
                due += step;
                auto target = start_tp + std::chrono::duration<double>(due);
                auto now = std::chrono::steady_clock::now();
                if (target > now) {
                    std::this_thread::sleep_for(target - now);
                }
            }
            prev_t = item.t;
        }
        json parsed = json::parse(item.payload, nullptr, false);
        if (!parsed.is_discarded()) {
            if (!on_msg(parsed)) break;
        }
    }
}

}  // namespace sheriff
