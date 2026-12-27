// server.cpp – Project SHERIFF ground-station server (C++ / Crow)
//
// g++ -std=c++17 -O2 server.cpp validator.cpp storage.cpp \
//     -lpthread -lsqlite3 -o sheriff_server

#include "server.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <functional>

namespace sheriff {

static void sleep_s(double s) {
    std::this_thread::sleep_for(
        std::chrono::milliseconds(static_cast<int>(s * 1000)));
}

static std::string mission_timestamp() {
    std::time_t now = std::time(nullptr);
    struct tm buf{};
#ifdef _WIN32
    localtime_s(&buf, &now);
#else
    localtime_r(&now, &buf);
#endif
    char out[64];
    std::strftime(out, sizeof(out), "mission %Y-%m-%d %H:%M:%S", &buf);
    return out;
}


// Crow sends the close() text as the whole close frame body, but a close body must start with
// a 2-byte status code (RFC 6455 5.5.1); without it a client reads "do" of "done" as code 25711.
static std::string close_payload(unsigned code, const std::string& reason) {
    std::string out;
    out.push_back(static_cast<char>((code >> 8) & 0xFF));
    out.push_back(static_cast<char>(code & 0xFF));
    return out + reason;
}

// ── is_local ────────────────────────────────────────

bool is_local(const std::string& raw_ip) {
    std::string ip = raw_ip;
    const std::string mapped = "::ffff:";
    if (ip.rfind(mapped, 0) == 0) ip = ip.substr(mapped.size());

    if (ip == "::1" || ip == "0:0:0:0:0:0:0:1") return true;
    if (ip.rfind("127.", 0) == 0)     return true;
    if (ip.rfind("10.", 0) == 0)      return true;
    if (ip.rfind("192.168.", 0) == 0) return true;
    if (ip.rfind("169.254.", 0) == 0) return true;

    if (ip.rfind("172.", 0) == 0) {
        auto d1 = ip.find('.'), d2 = ip.find('.', d1 + 1);
        if (d1 != std::string::npos && d2 != std::string::npos) {
            try {
                int oct2 = std::stoi(ip.substr(d1 + 1, d2 - d1 - 1));
                if (oct2 >= 16 && oct2 <= 31) return true;
            } catch (...) { return false; }
        }
    }
    return false;
}


// ── VehicleConn ─────────────────────────────────────

void VehicleConn::send(const json& data) {
    if (ws && connected) {
        try { ws->send_text(data.dump()); }
        catch (...) { connected = false; }
    }
}

void VehicleConn::touch() {
    last_seen_ = Clock::now();
    if (link_lost) {
        link_lost = false;
        std::cout << "[LINK] restored (touch)" << std::endl;
    }
}

double VehicleConn::silence_s() const {
    return std::chrono::duration<double>(Clock::now() - last_seen_).count();
}


// ── UIPool ──────────────────────────────────────────

void UIPool::add(crow::websocket::connection* ws) {
    std::lock_guard<std::mutex> lk(mtx_);
    clients_.push_back(ws);
}

void UIPool::remove(crow::websocket::connection* ws) {
    std::lock_guard<std::mutex> lk(mtx_);
    clients_.erase(std::remove(clients_.begin(), clients_.end(), ws), clients_.end());
}

void UIPool::broadcast(const json& data) {
    std::string text = data.dump();
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<crow::websocket::connection*> dead;
    for (auto* c : clients_) {
        try { c->send_text(text); }
        catch (...) { dead.push_back(c); }
    }
    for (auto* d : dead)
        clients_.erase(std::remove(clients_.begin(), clients_.end(), d), clients_.end());
}

int UIPool::count() const {
    std::lock_guard<std::mutex> lk(mtx_);
    return static_cast<int>(clients_.size());
}


// ── LossCounter ─────────────────────────────────────

void LossCounter::record(const std::string& source, const std::string& msg_type, long long seq) {
    std::lock_guard<std::mutex> lk(mtx_);
    auto key = std::make_pair(source, msg_type);
    auto it = expected_.find(key);
    if (it != expected_.end()) {
        long long gap = seq - it->second;
        if (gap > 0)       { lost_ += static_cast<int>(gap); received_++; }
        else if (gap == 0) { received_++; }
    } else {
        received_++;
    }
    expected_[key] = seq + 1;
}

double LossCounter::rate() const {
    std::lock_guard<std::mutex> lk(mtx_);
    int total = received_ + lost_;
    if (total == 0) return 0.0;
    return std::round(static_cast<double>(lost_) / total * 10000.0) / 10000.0;
}

void LossCounter::reset() {
    std::lock_guard<std::mutex> lk(mtx_);
    expected_.clear();
    received_ = 0;
    lost_ = 0;
}


// ── LinkMonitor ─────────────────────────────────────

LinkMonitor::LinkMonitor(VehicleConn& v, UIPool& u, LossCounter& l,
                         const Config& c, Storage& s)
    : vehicle_(v), ui_(u), loss_(l), cfg_(c), storage_(s) {}

LinkMonitor::~LinkMonitor() { stop(); }

void LinkMonitor::start() {
    running_ = true;
    heartbeat_thread_ = std::thread(&LinkMonitor::heartbeat_loop, this);
    ping_thread_      = std::thread(&LinkMonitor::ping_loop, this);
}

void LinkMonitor::stop() {
    running_ = false;
    sleep_cv_.notify_all();
    if (heartbeat_thread_.joinable()) heartbeat_thread_.join();
    if (ping_thread_.joinable())      ping_thread_.join();
}

void LinkMonitor::mark_outage() {
    storage_.mark_link("LINK_LOST", loss_.rate(), rtt_ms());
}

void LinkMonitor::mark_restored(double t) {
    if (storage_.outage_open())
        storage_.mark_link("CONNECTED", t, loss_.rate(), rtt_ms());
}

void LinkMonitor::heartbeat_loop() {
    while (running_) {
        { std::unique_lock<std::mutex> lk(sleep_mtx_);
          sleep_cv_.wait_for(lk, std::chrono::milliseconds(static_cast<int>(cfg_.link_check_s * 1000)),
                             [this]{ return !running_.load(); }); }
        if (!running_) break;
        std::lock_guard<std::mutex> lk(vehicle_.mtx);
        if (!vehicle_.connected) continue;
        double silence = vehicle_.silence_s();

        if (silence > cfg_.link_timeout_s && !vehicle_.link_lost) {
            vehicle_.link_lost = true;
            std::cout << "[LINK] LINK_LOST – " << silence << "s" << std::endl;
            ui_.broadcast(link_msg("LINK_LOST"));
            mark_outage();
        } else if (!vehicle_.link_lost) {
            ui_.broadcast(link_msg("CONNECTED"));
        }
    }
}

void LinkMonitor::ping_loop() {
    while (running_) {
        { std::unique_lock<std::mutex> lk(sleep_mtx_);
          sleep_cv_.wait_for(lk, std::chrono::milliseconds(static_cast<int>(cfg_.ping_interval_s * 1000)),
                             [this]{ return !running_.load(); }); }
        if (!running_) break;
        std::lock_guard<std::mutex> lk(vehicle_.mtx);
        if (!vehicle_.connected || vehicle_.link_lost) continue;

        json p;
        { std::lock_guard<std::mutex> pl(ping_mtx_);
          ping_id_++; ping_time_ = Clock::now();
          p["type"] = "ping"; p["id"] = ping_id_; }   // ping_id_ kilidin içinde okunuyor
        vehicle_.send(p);
    }
}

void LinkMonitor::handle_pong(const json& pong) {
    std::lock_guard<std::mutex> lk(ping_mtx_);
    if (!pong.contains("id")) return;
    long long id = pong["id"].get<long long>();
    if (id == ping_id_ && ping_id_ > 0) {
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - ping_time_).count();
        rtt_ms_ = std::round(ms * 10.0) / 10.0;
    }
}

std::optional<double> LinkMonitor::rtt_ms() const {
    std::lock_guard<std::mutex> lk(ping_mtx_);
    return rtt_ms_;
}

json LinkMonitor::link_msg(const std::string& status) const {
    json m;
    m["type"] = "link"; m["status"] = status; m["loss_rate"] = loss_.rate();
    auto rtt = rtt_ms();
    m["rtt_ms"] = rtt.has_value() ? json(*rtt) : json(nullptr);
    return m;
}


// ── CommandHandler ──────────────────────────────────

CommandHandler::CommandHandler(VehicleConn& v, UIPool& u, const Config& c)
    : vehicle_(v), ui_(u), cfg_(c) {}

CommandHandler::~CommandHandler() {
    stopping_ = true;
    std::lock_guard<std::mutex> lk(threads_mtx_);
    for (auto& tt : threads_)
        if (tt.thread.joinable()) tt.thread.join();
}

void CommandHandler::spawn_thread(std::function<void(std::shared_ptr<std::atomic<bool>>)> fn) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lk(threads_mtx_);
    threads_.push_back({std::thread([fn, done]() { fn(done); done->store(true); }), done});
}

void CommandHandler::send(const json& cmd_data) {
    long long cmd_id = cmd_data.value("cmd_id", 0LL);
    { std::lock_guard<std::mutex> lk(mtx);
      PendingCmd pc; pc.data = cmd_data; pc.sent_at = Clock::now();
      pending[cmd_id] = pc; }
    { std::lock_guard<std::mutex> lk(vehicle_.mtx);
      vehicle_.send(cmd_data); }

    std::string type = cmd_data.value("type", "");
    std::string action = cmd_data.value("action", "");

    std::cout << "[CMD] sent " << type;
    if (!action.empty()) std::cout << " " << action;
    std::cout << " id=" << cmd_id << std::endl;

    if (type == "COMMAND" && action == "STOP")
        spawn_thread([this, cmd_id, cmd_data](auto done) { retry_stop(cmd_id, cmd_data, done); });

    spawn_thread([this, cmd_id](auto done) { ack_timeout(cmd_id, done); });
}

void CommandHandler::handle_ack(const json& ack) {
    if (!ack.contains("cmd_id")) return;
    long long cmd_id = ack["cmd_id"].get<long long>();

    { std::lock_guard<std::mutex> lk(mtx);
      auto it = pending.find(cmd_id);
      if (it != pending.end()) it->second.acked = true; }

    // ack'ı olduğu gibi UI'ya ilet (reason dahil)
    ui_.broadcast(ack);
}

void CommandHandler::retry_stop(long long cmd_id, json data,
                                std::shared_ptr<std::atomic<bool>> /*done*/) {
    while (!stopping_) {
        sleep_s(cfg_.stop_retry_s);
        { std::lock_guard<std::mutex> lk(mtx);
          auto it = pending.find(cmd_id);
          if (it == pending.end() || it->second.acked) return; }
        { std::lock_guard<std::mutex> lk(vehicle_.mtx);
          vehicle_.send(data); }
    }
}

void CommandHandler::ack_timeout(long long cmd_id,
                                 std::shared_ptr<std::atomic<bool>> /*done*/) {
    sleep_s(cfg_.ack_timeout_s);
    bool timeout = false;
    { std::lock_guard<std::mutex> lk(mtx);
      auto it = pending.find(cmd_id);
      timeout = (it != pending.end() && !it->second.acked); }
    if (timeout) {
        json m; m["type"]="ack"; m["cmd_id"]=cmd_id;
        m["ok"]=false; m["reason"]="timeout";
        ui_.broadcast(m);
    }
}

std::vector<json> CommandHandler::cancel_all() {
    std::vector<json> stops;
    std::lock_guard<std::mutex> lk(mtx);
    for (auto& [id, pc] : pending) {
        if (!pc.acked && pc.data.value("type","")=="COMMAND"
                      && pc.data.value("action","")=="STOP")
            stops.push_back(pc.data);
        pc.acked = true;
    }
    pending.clear();
    return stops;
}

void CommandHandler::resend_stop(const json& stop_data) {
    long long cmd_id = stop_data["cmd_id"].get<long long>();
    { std::lock_guard<std::mutex> lk(mtx);
      PendingCmd pc; pc.data = stop_data; pc.sent_at = Clock::now();
      pending[cmd_id] = pc; }
    { std::lock_guard<std::mutex> lk(vehicle_.mtx);
      vehicle_.send(stop_data); }
    spawn_thread([this, cmd_id, stop_data](auto done) { retry_stop(cmd_id, stop_data, done); });
}

void CommandHandler::cleanup() {
    // eski pending komutları sil
    auto cutoff = Clock::now() - std::chrono::seconds(static_cast<int>(cfg_.cleanup_s));
    { std::lock_guard<std::mutex> lk(mtx);
      for (auto it = pending.begin(); it != pending.end(); )
          it = (it->second.sent_at < cutoff) ? pending.erase(it) : std::next(it); }

    // biten thread'leri join edip temizle
    std::lock_guard<std::mutex> lk(threads_mtx_);
    for (auto it = threads_.begin(); it != threads_.end(); ) {
        if (it->done->load()) {
            if (it->thread.joinable()) it->thread.join();
            it = threads_.erase(it);
        } else {
            ++it;
        }
    }
}


// ── PhaseTracker ────────────────────────────────────

void PhaseTracker::update(const std::string& phase, double t) {
    std::lock_guard<std::mutex> lk(mtx_);
    if (current_.empty()) { current_ = phase; entered_at_ = t; return; }
    if (phase != current_) {
        durations_[current_] += (t - entered_at_);
        current_ = phase; entered_at_ = t;
        if (phase == "ACQUIRE" && !mission_start_.has_value())
            mission_start_ = t;
    }
}

json PhaseTracker::summary() const {
    std::lock_guard<std::mutex> lk(mtx_);
    json r;
    r["phase"] = current_.empty() ? json(nullptr) : json(current_);
    r["mission_start"] = mission_start_.has_value() ? json(*mission_start_) : json(nullptr);
    json d = json::object();
    for (auto& [p, v] : durations_) d[p] = std::round(v * 10.0) / 10.0;
    r["durations"] = d;
    return r;
}


// ── State ───────────────────────────────────────────

State::State(const Config& c)
    : cfg(c), storage(cfg.db_path),
      monitor(vehicle, ui, loss, cfg, storage),
      commands(vehicle, ui, cfg) {}

void State::cleanup_loop() {
    while (running) {
        std::unique_lock<std::mutex> lk(cleanup_mtx);
        cleanup_cv.wait_for(lk, std::chrono::seconds(static_cast<int>(cfg.cleanup_s)),
                            [this]{ return !running.load(); });
        if (!running) break;
        commands.cleanup();
    }
}

void State::update_mission(const std::string& action, bool ok) {
    if (!ok) return;
    if (action == "START_MISSION") {
        // the vehicle refuses START while its mission runs, so an accepted START is always a new mission.
        // One still open here was ended by the vehicle itself (link lost): close it, do not add to it.
        if (auto old = storage.end_mission("INTERRUPTED"))
            std::cout << "[STORAGE] mission " << *old << " interrupted" << std::endl;
        long long mid = storage.start_mission(mission_timestamp());
        std::cout << "[STORAGE] mission " << mid << " started" << std::endl;
    } else if (action == "STOP" && storage.mission_id().has_value()) {
        auto mid = storage.end_mission("STOPPED");
        if (mid) std::cout << "[STORAGE] mission " << *mid << " stopped" << std::endl;
    }
}


// ── run_server ──────────────────────────────────────

void run_server(const Config& cfg) {
    if (cfg.access_key.empty()) {
        std::cerr << "HATA: Erişim anahtarı belirtilmedi.\n"
                  << "  --key KEY veya SHERIFF_KEY=... kullanın.\n";
        return;
    }

    auto state = std::make_shared<State>(cfg);
    crow::SimpleApp app;

    // ── /ws/vehicle ──

    CROW_WEBSOCKET_ROUTE(app, "/ws/vehicle")

        .onaccept([state](const crow::request& req, void**) -> bool {
            if (!is_local(req.remote_ip_address)) return false;
            auto kp = req.url_params.get("key");
            return kp && std::string(kp) == state->cfg.access_key;
        })

        .onopen([state](crow::websocket::connection& conn) {
            std::vector<json> unacked;
            crow::websocket::connection* old_ws = nullptr;
            {
                std::lock_guard<std::mutex> lk(state->vehicle.mtx);
                old_ws = (state->vehicle.ws && state->vehicle.ws != &conn)
                         ? state->vehicle.ws : nullptr;
                unacked = state->commands.cancel_all();
                state->vehicle.ws = &conn;
                state->vehicle.connected = true;
                state->vehicle.link_lost = false;
                state->vehicle.touch();
                { std::lock_guard<std::mutex> vl(state->validator_mtx);
                  state->validator.reset_seq(); }
                state->loss.reset();
            }
            // close eski ws'yi kilidin DIŞINDA yap → deadlock yok
            if (old_ws) try { old_ws->close(close_payload(1000, "replaced")); } catch (...) {}

            state->ui.broadcast(state->monitor.link_msg("CONNECTED"));
            for (auto& s : unacked) state->commands.resend_stop(s);
        })

        .onmessage([state](crow::websocket::connection&,
                           const std::string& data, bool) {

            Result result;
            { std::lock_guard<std::mutex> lk(state->validator_mtx);
              result = state->validator.check_vehicle(data); }
            if (!result.ok) {
                std::cout << "[VEHICLE] rejected: " << result.reason
                          << " – " << result.detail << std::endl;
                return;
            }

            { std::lock_guard<std::mutex> lk(state->vehicle.mtx);
              state->vehicle.touch(); }

            // result.message zaten json, tekrar parse etmiyoruz
            const json& msg = result.message;
            const std::string& mt = result.msg_type;

            if (mt == "telemetry" || mt == "event" || mt == "heartbeat")
                state->loss.record(msg.value("source",""), mt, msg.value("seq",0LL));

            if (mt == "telemetry" || mt == "heartbeat")
                state->monitor.mark_restored(msg.value("t", 0.0));

            if (mt == "telemetry") {
                state->phases.update(msg.value("phase",""), msg.value("t",0.0));
                { std::lock_guard<std::mutex> lk(state->tel_mtx);
                  state->last_telemetry = msg; }
                state->storage.put_telemetry(msg);
                int c = state->telemetry_count.fetch_add(1) + 1;
                if (c % state->cfg.ui_throttle_every == 0)
                    state->ui.broadcast(msg);
            }
            else if (mt == "event") {
                state->ui.broadcast(msg);
                state->storage.put_event(msg);
                if (msg.value("event","") == "CAPTURE_LOGGED"
                        && state->storage.mission_id().has_value())
                    state->storage.end_mission("DONE");
            }
            else if (mt == "pong") {
                state->monitor.handle_pong(msg);
            }
            else if (mt == "ack") {
                std::string action;
                { std::lock_guard<std::mutex> lk(state->commands.mtx);
                  auto it = state->commands.pending.find(msg.value("cmd_id",0LL));
                  // only the first ack of a command changes the mission record
                  if (it != state->commands.pending.end() && !it->second.acked)
                      action = it->second.data.value("action",""); }
                state->commands.handle_ack(msg);
                state->update_mission(action, msg.value("ok",false));
            }
        })

        .onclose([state](crow::websocket::connection& conn, const std::string&) {
            std::lock_guard<std::mutex> lk(state->vehicle.mtx);
            if (state->vehicle.ws != &conn) return;
            state->vehicle.ws = nullptr;
            state->vehicle.connected = false;
            state->ui.broadcast(state->monitor.link_msg("LINK_LOST"));
            state->monitor.mark_outage();
        });

    // ── /ws/ui ──

    CROW_WEBSOCKET_ROUTE(app, "/ws/ui")

        .onaccept([state](const crow::request& req, void**) -> bool {
            if (!is_local(req.remote_ip_address)) return false;
            auto kp = req.url_params.get("key");
            return kp && std::string(kp) == state->cfg.access_key;
        })

        .onopen([state](crow::websocket::connection& conn) {
            state->ui.add(&conn);
            // the last telemetry first, then the link status: the UI takes telemetry as a sign that the
            // link works, so an old one after LINK_LOST would show CONNECTED while the vehicle is away
            { std::lock_guard<std::mutex> lk(state->tel_mtx);
              if (!state->last_telemetry.is_null())
                  try { conn.send_text(state->last_telemetry.dump()); } catch (...) {} }
            { std::lock_guard<std::mutex> lk(state->vehicle.mtx);
              std::string ls = (state->vehicle.connected && !state->vehicle.link_lost)
                               ? "CONNECTED" : "LINK_LOST";
              try { conn.send_text(state->monitor.link_msg(ls).dump()); } catch (...) {} }
        })

        .onmessage([state](crow::websocket::connection& conn,
                           const std::string& data, bool) {
            Result result;
            { std::lock_guard<std::mutex> lk(state->validator_mtx);
              result = state->validator.check_command(data); }

            if (!result.ok) {
                if (result.cmd_id.has_value()) {
                    json n; n["type"]="ack"; n["cmd_id"]=*result.cmd_id;
                    n["ok"]=false; n["reason"]=result.reason;
                    try { conn.send_text(n.dump()); } catch (...) {}
                }
                return;
            }
            { std::lock_guard<std::mutex> lk(state->vehicle.mtx);
              if (!state->vehicle.connected) {
                  json e; e["type"]="ack";
                  if (result.cmd_id.has_value()) e["cmd_id"]=*result.cmd_id;
                  e["ok"]=false; e["reason"]="vehicle_not_connected";
                  try { conn.send_text(e.dump()); } catch (...) {}
                  return;
              } }
            state->commands.send(result.message);
        })

        .onclose([state](crow::websocket::connection& conn, const std::string&) {
            state->ui.remove(&conn);
        });

    // ── /health ──

    CROW_ROUTE(app, "/health")([state]() {
        json r; r["server"] = "running";
        { std::lock_guard<std::mutex> lk(state->vehicle.mtx);
          r["vehicle"] = state->vehicle.connected;
          r["link_lost"] = state->vehicle.link_lost; }
        r["ui_clients"] = state->ui.count();
        auto res = crow::response(200, r.dump());
        res.set_header("Content-Type", "application/json");
        return res;
    });

    // ── /status ──

    CROW_ROUTE(app, "/status")([state]() {
        json r;
        { std::lock_guard<std::mutex> lk(state->vehicle.mtx);
          r["vehicle"]["connected"] = state->vehicle.connected;
          r["vehicle"]["link_lost"] = state->vehicle.link_lost; }
        r["link"]["loss_rate"] = state->loss.rate();
        auto rtt = state->monitor.rtt_ms();
        r["link"]["rtt_ms"] = rtt.has_value() ? json(*rtt) : json(nullptr);
        r["phase"] = state->phases.summary();
        { std::lock_guard<std::mutex> lk(state->validator_mtx);
          r["validator"]["accepted"] = state->validator.accepted();
          r["validator"]["rejected"] = state->validator.rejected(); }
        r["ui_clients"] = state->ui.count();
        r["storage"] = state->storage.stats();
        { std::lock_guard<std::mutex> lk(state->commands.mtx);
          r["pending_commands"] = static_cast<int>(state->commands.pending.size()); }
        auto res = crow::response(200, r.dump(2));
        res.set_header("Content-Type", "application/json");
        return res;
    });

    // ── /missions ──

    CROW_ROUTE(app, "/missions")([state]() {
        auto res = crow::response(200, state->storage.list_missions().dump(2));
        res.set_header("Content-Type", "application/json");
        return res;
    });

    CROW_ROUTE(app, "/missions/<int>")([state](int id) {
        auto s = state->storage.mission_summary(static_cast<long long>(id));
        if (!s) {
            auto res = crow::response(404, R"({"error":"not found"})");
            res.set_header("Content-Type", "application/json");
            return res;
        }
        auto res = crow::response(200, s->dump(2));
        res.set_header("Content-Type", "application/json");
        return res;
    });

    // ── /ws/replay?id=N&key=K ──

    // replay bağlantılarının alive flag'leri (onclose'dan erişim için)
    auto replay_map_mtx = std::make_shared<std::mutex>();
    auto replay_map = std::make_shared<
        std::map<crow::websocket::connection*, std::shared_ptr<ReplayCtx>>>();

    CROW_WEBSOCKET_ROUTE(app, "/ws/replay")

        .onaccept([state](const crow::request& req, void** userdata) -> bool {
            if (!is_local(req.remote_ip_address)) return false;
            auto kp = req.url_params.get("key");
            if (!kp || std::string(kp) != state->cfg.access_key) return false;
            auto idp = req.url_params.get("id");
            if (!idp) return false;
            try {
                long long mid = std::stoll(idp);
                if (!state->storage.mission_exists(mid)) return false;
                // speed: 1 = real time (default), 4 = four times faster, 0 = as fast as possible
                double speed = 1.0;
                if (auto sp = req.url_params.get("speed")) speed = std::stod(sp);
                if (!(speed >= 0.0) || speed > 100.0) return false;
                auto* rq = new ReplayStart{mid, speed};
                *userdata = rq;
            } catch (...) { return false; }
            return true;
        })

        .onopen([state, replay_map_mtx, replay_map](crow::websocket::connection& conn) {
            std::unique_ptr<ReplayStart> rq(static_cast<ReplayStart*>(conn.userdata()));
            conn.userdata(nullptr);
            if (!rq) return;
            long long mid = rq->mission_id;
            std::optional<double> speed;
            if (rq->speed > 0.0) speed = rq->speed;

            auto ctx = std::make_shared<ReplayCtx>();
            { std::lock_guard<std::mutex> lk(*replay_map_mtx);
              (*replay_map)[&conn] = ctx; }

            auto* cp = &conn;
            std::thread([cp, state, mid, speed, ctx]() {
                state->storage.replay(mid,
                    [cp, ctx](const json& m) -> bool {
                        std::lock_guard<std::mutex> lk(ctx->mtx);
                        if (!ctx->alive) return false;
                        try { cp->send_text(m.dump()); return true; }
                        catch (...) { ctx->alive = false; return false; }
                    }, speed, 2.0);
                std::lock_guard<std::mutex> lk(ctx->mtx);
                if (ctx->alive) {
                    json done = {{"type","replay_done"},{"mission_id",mid}};
                    try { cp->send_text(done.dump()); } catch (...) {}
                    try { cp->close(close_payload(1000, "done")); } catch (...) {}
                }
            }).detach();
        })

        .onmessage([](crow::websocket::connection&, const std::string&, bool) {})
        .onclose([replay_map_mtx, replay_map](crow::websocket::connection& conn, const std::string&) {
            std::shared_ptr<ReplayCtx> ctx;
            { std::lock_guard<std::mutex> lk(*replay_map_mtx);
              auto it = replay_map->find(&conn);
              if (it != replay_map->end()) { ctx = it->second; replay_map->erase(it); } }
            if (ctx) {
                std::lock_guard<std::mutex> lk(ctx->mtx);
                ctx->alive = false;
            }
        });

    // ── start ──

    state->storage.start();
    state->monitor.start();
    state->cleanup_thread = std::thread(&State::cleanup_loop, state.get());

    std::cout << "===========================================" << std::endl;
    std::cout << "  SHERIFF Ground Station" << std::endl;
    std::cout << "  Port: " << state->cfg.port << std::endl;
    std::cout << "  DB:   " << state->cfg.db_path << std::endl;
    std::cout << "===========================================" << std::endl;

    app.port(state->cfg.port).multithreaded().run();

    // shutdown: cleanup_loop hemen uyanır (cv), 30s beklemez
    state->running = false;
    state->cleanup_cv.notify_all();
    state->monitor.stop();
    state->storage.stop();
    if (state->cleanup_thread.joinable()) state->cleanup_thread.join();
}

}  // namespace sheriff


#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>   // CommandLineToArgvW

// Windows gives argv in the local code page (e.g. Turkish cp1254), but SQLite wants UTF-8 file names.
// A database path like C:\Users\ELİF\... would then not open. Read the arguments again as UTF-8.
static std::string to_utf8(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), n, nullptr, nullptr);
    return out;
}

static std::vector<std::string> utf8_args() {
    std::vector<std::string> out;
    int n = 0;
    LPWSTR* w = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 0; w && i < n; ++i) out.push_back(to_utf8(w[i]));
    if (w) LocalFree(w);
    return out;
}

static std::optional<std::string> env_utf8(const wchar_t* name) {
    const wchar_t* v = _wgetenv(name);
    if (!v) return std::nullopt;
    return to_utf8(v);
}
#else
static std::optional<std::string> env_utf8(const char* name) {
    const char* v = std::getenv(name);
    if (!v) return std::nullopt;
    return std::string(v);
}
#endif

int main(int argc, char* argv[]) {
    sheriff::Config cfg;
#ifdef _WIN32
    std::vector<std::string> args = utf8_args();
    std::vector<char*> arg_ptrs;
    for (auto& a : args) arg_ptrs.push_back(a.data());
    if (!arg_ptrs.empty()) { argc = static_cast<int>(arg_ptrs.size()); argv = arg_ptrs.data(); }
#define SHERIFF_ENV(name) env_utf8(L##name)
#else
#define SHERIFF_ENV(name) env_utf8(name)
#endif

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if      (arg == "--port"     && i+1 < argc) cfg.port = std::stoi(argv[++i]);
        else if (arg == "--key"      && i+1 < argc) cfg.access_key = argv[++i];
        else if (arg == "--throttle" && i+1 < argc) cfg.ui_throttle_every = std::max(1, std::stoi(argv[++i]));
        else if (arg == "--db"       && i+1 < argc) cfg.db_path = argv[++i];
        // timing options (the tests use shorter times so they run fast)
        else if (arg == "--link-timeout"  && i+1 < argc) cfg.link_timeout_s  = std::stod(argv[++i]);
        else if (arg == "--link-check"    && i+1 < argc) cfg.link_check_s    = std::stod(argv[++i]);
        else if (arg == "--ping-interval" && i+1 < argc) cfg.ping_interval_s = std::stod(argv[++i]);
        else if (arg == "--stop-retry"    && i+1 < argc) cfg.stop_retry_s    = std::stod(argv[++i]);
        else if (arg == "--ack-timeout"   && i+1 < argc) cfg.ack_timeout_s   = std::stod(argv[++i]);
        else if (arg == "-h" || arg == "--help") {
            std::cout << "sheriff_server [--port N] [--key K] [--throttle N] [--db PATH]\n"
                      << "               [--link-timeout S] [--link-check S] [--ping-interval S]\n"
                      << "               [--stop-retry S] [--ack-timeout S]\n"
                      << "Env: SHERIFF_KEY, SHERIFF_DB\n";
            return 0;
        }
    }

    if (cfg.access_key.empty()) {
        if (auto ek = SHERIFF_ENV("SHERIFF_KEY")) cfg.access_key = *ek;
    }
    if (cfg.db_path == "sheriff.db") {
        if (auto ed = SHERIFF_ENV("SHERIFF_DB")) cfg.db_path = *ed;
    }

    // an error at start (e.g. the database cannot be opened) is printed instead of a silent crash
    try {
        sheriff::run_server(cfg);
    } catch (const std::exception& e) {
        std::cerr << "sheriff_server error: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
