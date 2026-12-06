#include "storage.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace sheriff {

namespace {

const char* SCHEMA = R"SQL(
CREATE TABLE IF NOT EXISTS missions (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    name        TEXT,
    started_at  REAL NOT NULL,          -- computer clock, seconds since 1970
    ended_at    REAL,
    status      TEXT NOT NULL,          -- RUNNING, DONE, STOPPED, INTERRUPTED ...
    dropped_tel INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS telemetry (
    mission_id  INTEGER NOT NULL,
    recv_ts     REAL NOT NULL,          -- when the server got it
    source      TEXT,
    seq         INTEGER,
    t           REAL,                   -- vehicle time from the message
    phase       TEXT,
    payload     TEXT NOT NULL           -- full message as JSON
);
CREATE TABLE IF NOT EXISTS events (
    id          INTEGER PRIMARY KEY AUTOINCREMENT,
    mission_id  INTEGER,                -- NULL if no mission was running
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

double now_ts() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

double round_to(double x, int digits) {
    double p = std::pow(10.0, digits);
    return std::round(x * p) / p;
}

// A prepared statement that finalizes itself
class Stmt {
public:
    Stmt(sqlite3* db, const std::string& sql) : db_(db) {
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st_, nullptr) != SQLITE_OK)
            throw std::runtime_error(std::string("sqlite prepare: ") + sqlite3_errmsg(db));
    }
    ~Stmt() { sqlite3_finalize(st_); }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;

    Stmt& bind(int i, long long v) { sqlite3_bind_int64(st_, i, v); return *this; }
    Stmt& bind(int i, double v) { sqlite3_bind_double(st_, i, v); return *this; }
    Stmt& bind(int i, const std::string& v) {
        sqlite3_bind_text(st_, i, v.c_str(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
        return *this;
    }
    Stmt& bind_null(int i) { sqlite3_bind_null(st_, i); return *this; }
    template <typename T>
    Stmt& bind(int i, const std::optional<T>& v) { return v ? bind(i, *v) : bind_null(i); }

    // true while there is a row; throws on error
    bool step() {
        int rc = sqlite3_step(st_);
        if (rc == SQLITE_ROW) return true;
        if (rc == SQLITE_DONE) return false;
        throw std::runtime_error(std::string("sqlite step: ") + sqlite3_errmsg(db_));
    }
    void reset() { sqlite3_reset(st_); sqlite3_clear_bindings(st_); }

    bool is_null(int c) const { return sqlite3_column_type(st_, c) == SQLITE_NULL; }
    long long integer(int c) const { return sqlite3_column_int64(st_, c); }
    double real(int c) const { return sqlite3_column_double(st_, c); }
    std::string text(int c) const {
        const unsigned char* p = sqlite3_column_text(st_, c);
        return p ? reinterpret_cast<const char*>(p) : "";
    }
    std::optional<double> opt_real(int c) const { return is_null(c) ? std::nullopt : std::optional<double>(real(c)); }
    std::optional<long long> opt_int(int c) const {
        return is_null(c) ? std::nullopt : std::optional<long long>(integer(c));
    }

    // The current row as a JSON object (column name -> value)
    json row() const {
        json out = json::object();
        for (int c = 0; c < sqlite3_column_count(st_); c++) {
            const char* name = sqlite3_column_name(st_, c);
            switch (sqlite3_column_type(st_, c)) {
                case SQLITE_INTEGER: out[name] = integer(c); break;
                case SQLITE_FLOAT: out[name] = real(c); break;
                case SQLITE_NULL: out[name] = nullptr; break;
                default: out[name] = text(c);
            }
        }
        return out;
    }

private:
    sqlite3* db_;
    sqlite3_stmt* st_ = nullptr;
};

sqlite3* open_db(const std::string& path, int busy_ms) {
    sqlite3* db = nullptr;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(path.c_str(), &db, flags, nullptr) != SQLITE_OK) {
        std::string err = db ? sqlite3_errmsg(db) : "out of memory";
        sqlite3_close(db);
        throw std::runtime_error("cannot open database " + path + ": " + err);
    }
    sqlite3_busy_timeout(db, busy_ms);
    return db;
}

std::optional<double> opt_number(const json& m, const char* key) {
    auto it = m.find(key);
    if (it == m.end() || !it->is_number()) return std::nullopt;
    return it->get<double>();
}
std::optional<long long> opt_integer(const json& m, const char* key) {
    auto it = m.find(key);
    if (it == m.end() || !it->is_number_integer()) return std::nullopt;
    return it->get<long long>();
}
std::optional<std::string> opt_text(const json& m, const char* key) {
    auto it = m.find(key);
    if (it == m.end() || !it->is_string()) return std::nullopt;
    return it->get<std::string>();
}

}  // namespace

// ---------- start / stop ----------

Storage::Storage(std::string path, StorageOptions options) : path_(std::move(path)), opt_(options) {}

Storage::Storage(std::string path, std::size_t tel_max, std::size_t batch, double flush_s) : path_(std::move(path)) {
    opt_.tel_max = std::max<std::size_t>(1, tel_max);
    opt_.batch = std::max<std::size_t>(1, batch);
    opt_.flush_ms = std::max(5, static_cast<int>(flush_s * 1000));
}

Storage::~Storage() {
    try {
        stop();
    } catch (...) {
    }
}

void Storage::exec(sqlite3* db, const std::string& sql) {
    char* err = nullptr;
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        std::string msg = err ? err : "unknown error";
        sqlite3_free(err);
        throw std::runtime_error("sqlite: " + msg);
    }
}

void Storage::start() {
    rdb_ = open_db(path_, opt_.busy_ms);
    exec(rdb_, "PRAGMA journal_mode=WAL");
    exec(rdb_, "PRAGMA synchronous=NORMAL");
    exec(rdb_, SCHEMA);
    // a mission still RUNNING here means the program crashed last time
    Stmt(rdb_, "UPDATE missions SET status='INTERRUPTED', ended_at=? WHERE status='RUNNING'").bind(1, now_ts()).step();
    wdb_ = open_db(path_, opt_.busy_ms);
    exec(wdb_, "PRAGMA synchronous=NORMAL");
    {
        std::lock_guard<std::mutex> lk(mutex_);
        closing_ = false;
    }
    writer_ = std::thread(&Storage::writer_loop, this);
}

void Storage::stop() {
    if (!writer_.joinable()) return;
    if (mission_id()) end_mission("INTERRUPTED");
    {
        std::lock_guard<std::mutex> lk(mutex_);
        closing_ = true;
        paused_ = false;
    }
    wake_.notify_all();
    writer_.join();
    sqlite3_close(wdb_);
    sqlite3_close(rdb_);
    wdb_ = rdb_ = nullptr;
}

// ---------- missions ----------

long long Storage::start_mission(const std::string& name) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (mission_id_) throw std::runtime_error("mission " + std::to_string(*mission_id_) + " is still running");
    }
    long long id;
    {
        std::lock_guard<std::mutex> db(db_mutex_);
        Stmt st(rdb_, "INSERT INTO missions (name, started_at, status) VALUES (?, ?, 'RUNNING')");
        if (name.empty()) st.bind_null(1); else st.bind(1, name);
        st.bind(2, now_ts()).step();
        id = sqlite3_last_insert_rowid(rdb_);
    }
    std::lock_guard<std::mutex> lk(mutex_);
    mission_id_ = id;
    dropped_tel_ = 0;
    last_t_.reset();
    return id;
}

std::optional<long long> Storage::end_mission(const std::string& status) {
    long long mid;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (!mission_id_) return std::nullopt;
        mid = *mission_id_;
        mission_id_.reset();
    }
    flush();
    long long dropped;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        dropped = dropped_tel_;
    }
    std::lock_guard<std::mutex> db(db_mutex_);
    Stmt(rdb_, "UPDATE missions SET ended_at=?, status=?, dropped_tel=? WHERE id=?")
        .bind(1, now_ts()).bind(2, status).bind(3, dropped).bind(4, mid).step();
    return mid;
}

std::optional<long long> Storage::mission_id() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return mission_id_;
}

// ---------- queues ----------

void Storage::note_t(const json& msg) {
    auto t = opt_number(msg, "t");
    if (t && (!last_t_ || *t > *last_t_)) last_t_ = t;
}

void Storage::put_telemetry(const json& msg) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (!mission_id_) {
        ignored_tel_++;
        return;
    }
    note_t(msg);
    if (tel_q_.size() >= opt_.tel_max) {  // full: the oldest one goes
        tel_q_.pop_front();
        dropped_tel_++;
    }
    tel_q_.push_back({*mission_id_, now_ts(), msg});
    if (tel_q_.size() >= opt_.batch) wake_.notify_one();
}

void Storage::put_event(const json& msg) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        note_t(msg);
        evt_q_.push_back({mission_id_, now_ts(), opt_text(msg, "source").value_or(""), opt_integer(msg, "seq"),
                          opt_number(msg, "t"), opt_text(msg, "event").value_or(""), opt_text(msg, "phase"),
                          msg.dump()});
    }
    wake_.notify_one();
}

void Storage::mark_link(const std::string& status, std::optional<double> t, double loss_rate,
                        std::optional<double> rtt_ms) {
    if (status != "LINK_LOST" && status != "CONNECTED") throw std::invalid_argument("unknown link status " + status);
    {
        std::lock_guard<std::mutex> lk(mutex_);
        bool lost = status == "LINK_LOST";
        if (lost == outage_open_) return;  // already marked
        outage_open_ = lost;
        json msg = {{"type", "link"}, {"status", status}, {"loss_rate", loss_rate}, {"rtt_ms", nullptr}};
        if (rtt_ms) msg["rtt_ms"] = *rtt_ms;
        evt_q_.push_back({mission_id_, now_ts(), "server", std::nullopt, t ? t : last_t_,
                          lost ? "LINK_LOST" : "LINK_RESTORED", std::nullopt, msg.dump()});
    }
    wake_.notify_one();
}

void Storage::mark_link(const std::string& status, double loss_rate, std::optional<double> rtt_ms) {
    mark_link(status, std::optional<double>(), loss_rate, rtt_ms);
}

bool Storage::outage_open() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return outage_open_;
}

void Storage::set_writer_paused(bool paused) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        paused_ = paused;
    }
    wake_.notify_all();
}

bool Storage::flush(int timeout_ms) {
    std::unique_lock<std::mutex> lk(mutex_);
    if (!writer_.joinable()) return tel_q_.empty() && evt_q_.empty();
    wake_.notify_all();
    return drained_.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&] {
        if (!tel_q_.empty() || !evt_q_.empty()) wake_.notify_all();
        return tel_q_.empty() && evt_q_.empty() && !writing_;
    });
}

json Storage::stats() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return {{"mission_id", mission_id_ ? json(*mission_id_) : json(nullptr)},
            {"tel_queue", tel_q_.size() + inflight_tel_},
            {"evt_queue", evt_q_.size() + inflight_evt_},
            {"dropped_tel", dropped_tel_},
            {"ignored_tel", ignored_tel_},
            {"write_errors", write_errors_}};
}

// ---------- writer thread ----------

void Storage::writer_loop() {
    std::unique_lock<std::mutex> lk(mutex_);
    while (true) {
        wake_.wait_for(lk, std::chrono::milliseconds(opt_.flush_ms), [&] {
            return closing_ || (!paused_ && (!evt_q_.empty() || tel_q_.size() >= opt_.batch));
        });
        if (paused_ && !closing_) continue;
        if (tel_q_.empty() && evt_q_.empty()) {
            drained_.notify_all();
            if (closing_) return;
            continue;
        }
        // under load: keep writing full batches until the queue is small again (closing: write it all)
        lk.unlock();
        bool ok = write_batch(opt_.batch);
        lk.lock();
        drained_.notify_all();
        if (!ok && closing_) return;  // cannot write while closing: give up instead of hanging
    }
}

bool Storage::write_batch(std::size_t limit) {
    std::vector<EvtRow> evts;
    std::vector<TelRow> tels;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        evts.assign(std::make_move_iterator(evt_q_.begin()), std::make_move_iterator(evt_q_.end()));
        evt_q_.clear();
        std::size_t n = std::min(limit, tel_q_.size());
        for (std::size_t i = 0; i < n; i++) {
            tels.push_back(std::move(tel_q_.front()));
            tel_q_.pop_front();
        }
        writing_ = true;
        inflight_tel_ = tels.size();
        inflight_evt_ = evts.size();
    }
    bool ok = true;
    try {
        exec(wdb_, "BEGIN IMMEDIATE");
        try {
            if (!evts.empty()) {
                Stmt st(wdb_, "INSERT INTO events (mission_id, recv_ts, source, seq, t, event, phase, payload)"
                              " VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
                for (const EvtRow& e : evts) {
                    st.bind(1, e.mission_id).bind(2, e.recv_ts).bind(3, e.source).bind(4, e.seq).bind(5, e.t)
                        .bind(6, e.event).bind(7, e.phase).bind(8, e.payload);
                    st.step();
                    st.reset();
                }
            }
            if (!tels.empty()) {
                Stmt st(wdb_, "INSERT INTO telemetry (mission_id, recv_ts, source, seq, t, phase, payload)"
                              " VALUES (?, ?, ?, ?, ?, ?, ?)");
                for (const TelRow& r : tels) {
                    st.bind(1, r.mission_id).bind(2, r.recv_ts).bind(3, opt_text(r.msg, "source"))
                        .bind(4, opt_integer(r.msg, "seq")).bind(5, opt_number(r.msg, "t"))
                        .bind(6, opt_text(r.msg, "phase")).bind(7, r.msg.dump());
                    st.step();
                    st.reset();
                }
            }
            exec(wdb_, "COMMIT");
        } catch (...) {
            sqlite3_exec(wdb_, "ROLLBACK", nullptr, nullptr, nullptr);
            throw;
        }
    } catch (const std::exception&) {
        ok = false;
    }
    std::lock_guard<std::mutex> lk(mutex_);
    writing_ = false;
    inflight_tel_ = inflight_evt_ = 0;
    if (!ok) {
        write_errors_++;
        // events must not be lost: put them back in front, in the same order
        evt_q_.insert(evt_q_.begin(), std::make_move_iterator(evts.begin()), std::make_move_iterator(evts.end()));
    }
    return ok;
}

// ---------- reading ----------

json Storage::list_missions() {
    std::lock_guard<std::mutex> db(db_mutex_);
    Stmt st(rdb_,
            "SELECT m.*, (SELECT COUNT(*) FROM telemetry WHERE mission_id=m.id) AS telemetry_count,"
            " (SELECT COUNT(*) FROM events WHERE mission_id=m.id) AS event_count"
            " FROM missions m ORDER BY m.id DESC");
    json out = json::array();
    while (st.step()) out.push_back(st.row());
    return out;
}

bool Storage::mission_exists(long long mission_id) {
    std::lock_guard<std::mutex> db(db_mutex_);
    Stmt st(rdb_, "SELECT 1 FROM missions WHERE id=?");
    st.bind(1, mission_id);
    return st.step();
}

std::optional<json> Storage::mission_summary(long long mission_id) {
    std::lock_guard<std::mutex> db(db_mutex_);

    // ---- the mission row ----
    Stmt ms(rdb_, "SELECT name, started_at, ended_at, status, dropped_tel FROM missions WHERE id=?");
    ms.bind(1, mission_id);
    if (!ms.step()) return std::nullopt;
    double started = ms.real(1);
    std::optional<double> ended = ms.opt_real(2);
    long long dropped = ms.integer(4);
    json s = {{"mission_id", mission_id},
              {"name", ms.is_null(0) ? json(nullptr) : json(ms.text(0))},
              {"status", ms.text(3)},
              {"started_at", started},
              {"ended_at", ended ? json(*ended) : json(nullptr)},
              {"duration_s", round_to(ended.value_or(now_ts()) - started, 3)},
              {"dropped_by_storage", dropped}};

    // ---- telemetry, in arrival order ----
    struct Row {
        long long rid;
        long long seq;
        std::optional<double> t;
        std::string phase;
        std::optional<double> battery;
    };
    std::vector<Row> rows;
    {
        Stmt st(rdb_, "SELECT rowid, seq, t, phase, payload FROM telemetry WHERE mission_id=? ORDER BY rowid");
        st.bind(1, mission_id);
        while (st.step()) {
            json p = json::parse(st.text(4), nullptr, false);
            rows.push_back({st.integer(0), st.integer(1), st.opt_real(2), st.text(3),
                            p.is_discarded() ? std::nullopt : opt_number(p, "battery_v")});
        }
    }
    s["telemetry_count"] = rows.size();
    std::optional<double> first_t, last_t;
    if (rows.empty()) {
        s["rate_hz"] = 0.0;
        s["missing_seq"] = 0;
        s["reconnects"] = 0;
        s["link_loss_rate"] = 0.0;
        s["phase_time_s"] = json::object();
        s["final_phase"] = nullptr;
        s["battery_v"] = json::object();
    } else {
        // seq gaps in arrival order; seq going down means the vehicle reconnected and started again
        long long missing = 0, reconnects = 0;
        for (std::size_t i = 1; i < rows.size(); i++) {
            long long d = rows[i].seq - rows[i - 1].seq;
            if (d > 1) missing += d - 1;
            if (d <= 0) reconnects++;
        }
        // storage drops also leave gaps, take them out to get the loss on the link
        long long link_missing = std::max<long long>(0, missing - dropped);
        long long expected = static_cast<long long>(rows.size()) + missing;
        s["missing_seq"] = missing;
        s["reconnects"] = reconnects;
        s["link_loss_rate"] = expected ? round_to(double(link_missing) / double(expected), 4) : 0.0;

        // time in each phase: each row lasts until the next row (vehicle time);
        // gaps longer than GAP_S (outages) are not counted: no invented data
        std::vector<std::size_t> order(rows.size());
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
            double ta = rows[a].t.value_or(-1e300), tb = rows[b].t.value_or(-1e300);
            return ta != tb ? ta < tb : rows[a].rid < rows[b].rid;
        });
        std::map<std::string, double> phase_time;
        double covered = 0;
        for (std::size_t k = 0; k < order.size(); k++) {
            const Row& r = rows[order[k]];
            double dt = 0;
            if (k + 1 < order.size() && r.t && rows[order[k + 1]].t) {
                dt = *rows[order[k + 1]].t - *r.t;
                if (dt > GAP_S) dt = 0;
            }
            phase_time[r.phase] += dt;
            covered += dt;
        }
        json pt = json::object();
        for (const auto& [phase, v] : phase_time) pt[phase] = round_to(v, 3);
        s["phase_time_s"] = pt;
        s["rate_hz"] = covered > 0 ? round_to(double(rows.size() - 1) / covered, 2) : 0.0;
        s["final_phase"] = rows[order.back()].phase;

        const Row& first = rows[order.front()];
        const Row& last = rows[order.back()];
        std::optional<double> minimum;
        for (const Row& r : rows)
            if (r.battery && (!minimum || *r.battery < *minimum)) minimum = r.battery;
        auto j = [](const std::optional<double>& v) { return v ? json(*v) : json(nullptr); };
        s["battery_v"] = {{"start", j(first.battery)}, {"end", j(last.battery)}, {"min", j(minimum)}};

        for (const Row& r : rows) {
            if (!r.t) continue;
            if (!first_t || *r.t < *first_t) first_t = r.t;
            if (!last_t || *r.t > *last_t) last_t = r.t;
        }
    }

    // ---- events: counts, capture time, target losses, link outages ----
    struct Evt {
        std::string source, event;
        std::optional<double> t;
    };
    std::vector<Evt> evts;
    {
        Stmt st(rdb_, "SELECT source, event, t FROM events WHERE mission_id=? ORDER BY t, id");
        st.bind(1, mission_id);
        while (st.step()) evts.push_back({st.text(0), st.text(1), st.opt_real(2)});
    }
    json counts = json::object();
    std::optional<double> found_t, capture_t, first_vehicle_t;
    bool any_vehicle = false;
    for (const Evt& e : evts) {
        if (e.source == "server") continue;
        counts[e.event] = counts.value(e.event, 0) + 1;
        if (!any_vehicle) {
            any_vehicle = true;
            first_vehicle_t = e.t;
        }
        if (e.event == "TARGET_FOUND" && e.t && !found_t) found_t = e.t;
        if (e.event == "CAPTURE_LOGGED" && e.t && !capture_t) capture_t = e.t;
    }
    std::optional<double> start_t = first_t ? first_t : first_vehicle_t;

    // link outages: from each LINK_LOST to the next LINK_RESTORED (or the end of the data)
    std::vector<std::pair<std::optional<double>, std::optional<double>>> outages;
    std::optional<double> lost_at;
    bool open = false;
    for (const Evt& e : evts) {
        if (e.source != "server") continue;
        if (e.event == "LINK_LOST" && !open) {
            open = true;
            lost_at = e.t;
        } else if (e.event == "LINK_RESTORED" && open) {
            outages.push_back({lost_at, e.t});
            open = false;
        }
    }
    if (open) outages.push_back({lost_at, last_t});

    auto span = [](const std::optional<double>& a, const std::optional<double>& b) {
        return (a && b) ? json(round_to(*b - *a, 3)) : json(nullptr);
    };
    double outage_s = 0;
    for (const auto& [a, b] : outages)
        if (a && b) outage_s += round_to(*b - *a, 3);

    s["events"] = counts;
    s["captures"] = counts.value("CAPTURE_LOGGED", 0);
    s["target_losses"] = counts.value("TARGET_LOST", 0);
    s["capture_time_s"] = span(start_t, capture_t);        // mission start -> capture
    s["pursuit_to_capture_s"] = span(found_t, capture_t);  // first TARGET_FOUND -> capture
    s["link_outages"] = outages.size();
    s["link_outage_s"] = round_to(outage_s, 3);
    return s;
}

std::vector<ReplayItem> Storage::replay_items(long long mission_id) {
    std::lock_guard<std::mutex> db(db_mutex_);
    Stmt st(rdb_,
            "SELECT t, payload FROM ("
            "  SELECT t, 0 AS kind, rowid AS rid, payload FROM telemetry WHERE mission_id=?1"
            "  UNION ALL"
            "  SELECT t, 1 AS kind, id AS rid, payload FROM events WHERE mission_id=?1"
            ") ORDER BY t, kind, rid");
    st.bind(1, mission_id);
    std::vector<ReplayItem> out;
    while (st.step()) {
        json msg = json::parse(st.text(1), nullptr, false);
        if (!msg.is_discarded()) out.push_back({st.opt_real(0), std::move(msg)});
    }
    return out;
}

}  // namespace sheriff

namespace sheriff {

void Storage::replay(long long mission_id, const std::function<bool(const json&)>& on_msg,
                     std::optional<double> speed, std::optional<double> max_gap) {
    using clock = std::chrono::steady_clock;
    // Each message is due at (start + replay time so far): a late wake-up is caught up, not added up
    std::optional<double> prev_t;
    clock::time_point start;
    double due = 0;
    for (const ReplayItem& item : replay_items(mission_id)) {
        if (speed && *speed > 0 && item.t) {
            if (!prev_t) {
                start = clock::now();
            } else {
                double step = std::max((*item.t - *prev_t) / *speed, 0.0);
                if (max_gap && *max_gap > 0) step = std::min(step, *max_gap);
                due += step;
                std::this_thread::sleep_until(
                    start + std::chrono::duration_cast<clock::duration>(std::chrono::duration<double>(due)));
            }
            prev_t = item.t;
        }
        if (!on_msg(item.message)) break;
    }
}

}  // namespace sheriff
