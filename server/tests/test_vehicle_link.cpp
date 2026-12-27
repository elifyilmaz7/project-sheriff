// Tests for the vehicle side of the link (part 3, vehicle_link.cpp), run through the program
// sheriff_vehicle: VehicleLink with its simulated onboard side (MockOnboard).
// Most tests use it offline (no network, commands on its stdin). The last ones connect it to a test
// WebSocket server or to the real sheriff_server.
// vehicle_link.cpp uses POSIX sockets, so these tests run on Linux / Raspberry Pi / macOS only.
#define TEST_GROUP "test_vehicle_link"
#include "test_framework.h"
#include "test_tools.h"

#ifdef _WIN32

TEST_SKIPPED(all, "vehicle_link.cpp uses POSIX sockets (Linux / Raspberry Pi / macOS only)");

#else

#include <algorithm>
#include <cmath>
#include <list>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

using namespace tools;

namespace {

// One sheriff_vehicle program
class Vehicle {
public:
    // no url: offline
    explicit Vehicle(const std::string& url = "", const std::string& key = "k", std::vector<std::string> more = {})
        : program_(command(url, key, std::move(more))) {}

    json call(const std::string& cmd, const json& args = json::object()) { return program_.call(cmd, args); }
    json telemetry() { return call("telemetry").at("telemetry"); }
    // as if the server sent msg: {"replies": what the link answered, "calls": commands the onboard side executed}
    json deliver(const json& msg) { return call("incoming", {{"msg", msg}}); }
    void push_event(const std::string& event, const std::string& phase) {
        call("push_event", {{"event", event}, {"phase", phase}});
    }

private:
    static std::vector<std::string> command(const std::string& url, const std::string& key, std::vector<std::string> more) {
        std::vector<std::string> cmd = {find_program("sheriff_vehicle"), "--control-stdin"};
        cmd.insert(cmd.end(), more.begin(), more.end());
        if (url.empty()) cmd.push_back("--offline");
        else cmd.insert(cmd.end(), {"--url", url, "--key", key});
        return cmd;
    }
    JsonProgram program_;
};

// A TCP relay between the vehicle and the server. cut() drops the connection like a lost Wi-Fi link
// (both sides see it close); new connections go through again.
class TcpCutter {
public:
    explicit TcpCutter(int target_port) : target_port_(target_port), port_(free_port()) {
        listener_ = ::socket(AF_INET, SOCK_STREAM, 0);
        int yes = 1;
        ::setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
        sockaddr_in a = address(port_);
        if (::bind(listener_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listener_, 8) != 0) {
            ::close(listener_);
            throw std::runtime_error("TcpCutter cannot listen");
        }
        acceptor_ = std::thread([this] { accept_loop(); });
    }
    ~TcpCutter() {
        stop_ = true;
        acceptor_.join();
        cut();
        for (Link& l : links_) {
            l.up.join();
            l.down.join();
            ::close(l.car);
            ::close(l.server);
        }
        ::close(listener_);
    }
    int port() const { return port_; }
    void cut() {
        std::lock_guard<std::mutex> lock(mutex_);
        for (Link& l : links_) {
            ::shutdown(l.car, SHUT_RDWR);
            ::shutdown(l.server, SHUT_RDWR);
        }
    }

private:
    struct Link {
        int car, server;
        std::thread up, down;
    };

    static sockaddr_in address(int port) {
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<uint16_t>(port));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        return a;
    }

    static void pipe(int from, int to) {
        char buf[65536];
        ssize_t n;
        while ((n = ::recv(from, buf, sizeof buf, 0)) > 0)
            for (ssize_t done = 0; done < n;) {
                ssize_t w = ::send(to, buf + done, static_cast<std::size_t>(n - done), 0);   // SIGPIPE is ignored
                if (w <= 0) { n = 0; break; }
                done += w;
            }
        ::shutdown(from, SHUT_RDWR);
        ::shutdown(to, SHUT_RDWR);
    }

    void accept_loop() {
        while (!stop_) {
            pollfd p{listener_, POLLIN, 0};
            if (::poll(&p, 1, 20) <= 0) continue;
            int car = ::accept(listener_, nullptr, nullptr);
            if (car < 0) continue;
            int server = ::socket(AF_INET, SOCK_STREAM, 0);
            sockaddr_in a = address(target_port_);
            if (::connect(server, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
                ::close(car);
                ::close(server);
                continue;
            }
            std::lock_guard<std::mutex> lock(mutex_);
            links_.push_back({car, server, std::thread(pipe, car, server), std::thread(pipe, server, car)});
        }
    }

    int target_port_, port_, listener_ = -1;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    std::list<Link> links_;
    std::thread acceptor_;
};

json ack(int cmd_id, bool ok, const json& reason = nullptr) {
    json a = {{"type", "ack"}, {"cmd_id", cmd_id}, {"ok", ok}};
    a["reason"] = reason;
    return a;
}

}  // namespace

// ---------- telemetry ----------

TEST(test_telemetry_passes_the_server_validator) {
    Vehicle car;
    sheriff::Validator v;
    for (const char* phase : {"PATROL", "PURSUIT", "LOST", "PATROL"}) {
        car.call("set", {{"phase", phase}});
        sheriff::Result r = v.check_vehicle(car.telemetry().dump());
        CHECK_MSG(r.ok, std::string(phase) + ": " + r.reason + " " + r.detail);
    }
    CHECK(v.rejected().empty());
}

TEST(test_tof_out_of_range_is_sent_as_null) {
    Vehicle car;
    car.call("set", {{"tof", json::array({-1, 2500, 800})}});
    CHECK_EQ(car.telemetry().at("tof"), json::array({nullptr, nullptr, 800}));
    car.call("set", {{"tof", json::array({100})}});
    CHECK_EQ(car.telemetry().at("tof"), json::array({100, nullptr, nullptr}));
}

// ---------- commands ----------

TEST(test_ping_answered_with_pong) {
    Vehicle car;
    json a = car.deliver({{"type", "ping"}, {"id", 7}});
    CHECK_EQ(a.at("replies"), json::array({json{{"type", "pong"}, {"id", 7}}}));
    CHECK_EQ(a.at("calls"), json::array());
}

TEST(test_bad_command_rejected_with_reason) {
    Vehicle car;
    json a = car.deliver({{"type", "TUNE_PARAMS"}, {"cmd_id", 3}, {"w_ref", 700.0}});   // above 640
    CHECK_EQ(a.at("replies"), json::array({ack(3, false, "out_of_range")}));
    CHECK_EQ(a.at("calls"), json::array());
}

TEST(test_repeated_stop_runs_once_and_is_acked_every_time) {
    // the server resends the same STOP every 250 ms until it gets an ack
    Vehicle car;
    std::vector<json> sent, calls;
    for (int i = 0; i < 3; i++) {
        json a = car.deliver({{"type", "COMMAND"}, {"cmd_id", 5}, {"action", "STOP"}});
        for (const json& r : a.at("replies")) sent.push_back(r);
        for (const json& c : a.at("calls")) calls.push_back(c);
    }
    CHECK_EQ(calls.size(), 1);
    CHECK_EQ(sent, json::array({ack(5, true), ack(5, true), ack(5, true)}));
}

TEST(test_new_command_with_reused_cmd_id_is_executed) {
    Vehicle car;
    json first = car.deliver({{"type", "COMMAND"}, {"cmd_id", 1}, {"action", "START_MISSION"}});
    CHECK_EQ(car.call("state").at("phase"), "PURSUIT");
    json second = car.deliver({{"type", "COMMAND"}, {"cmd_id", 1}, {"action", "STOP"}});
    CHECK_EQ(first.at("calls").size(), 1);
    CHECK_EQ(first.at("calls").at(0).at("action"), "START_MISSION");
    CHECK_EQ(second.at("calls").size(), 1);
    CHECK_EQ(second.at("calls").at(0).at("action"), "STOP");
    CHECK_EQ(car.call("state").at("phase"), "PATROL");           // the vehicle really stopped
}

// ---------- time and offline events (seen by a test server) ----------

TEST(test_event_time_matches_telemetry_time) {
    WsServer srv;
    // the ESP32 was on for 100 s before the Pi program started
    Vehicle car(srv.url("/ws/vehicle"), "k", {"--boot-offset", "100"});
    std::shared_ptr<WsConn> conn = srv.accept();
    car.push_event("TARGET_FOUND", "ACQUIRE");
    std::vector<json> msgs = conn->read_for(0.5);
    std::vector<json> t = of_type(msgs, "telemetry");
    const double event_t = events(msgs).at(0).at("t").get<double>();
    CHECK(t.at(0).at("t") > 99);
    double nearest = 1e9;
    for (const json& m : t) nearest = std::min(nearest, std::abs(m.at("t").get<double>() - event_t));
    CHECK_MSG(nearest < 0.5, std::to_string(event_t));
}

TEST(test_events_are_buffered_while_offline) {
    const int port = free_port();                             // nothing listens on the port now
    Vehicle car("ws://127.0.0.1:" + std::to_string(port) + "/ws/vehicle");
    sleep_s(0.3);
    car.push_event("OBSTACLE_STOP", "PATROL");
    car.push_event("LOW_BATTERY", "PATROL");
    WsServer srv(port);                                       // the server starts
    std::vector<json> ev = events(srv.accept(6)->read_for(0.5));   // back-off is 1 s, 2 s, ...
    CHECK_EQ(column(ev, "event"), json::array({"OBSTACLE_STOP", "LOW_BATTERY"}));
    CHECK_EQ(column(ev, "seq"), json::array({0, 1}));
}

// ---------- end to end with the real sheriff_server ----------

TEST(test_vehicle_link_with_real_server) {
    TempDir dir;
    ServerProcess srv(dir.file("vl.db"));
    TcpCutter wifi(srv.port());                               // stands for the Wi-Fi between car and ground
    Vehicle car("ws://127.0.0.1:" + std::to_string(wifi.port()) + "/ws/vehicle", ServerProcess::KEY);
    for (int i = 0; i < 100 && srv.get("/health").body.at("vehicle") != true; i++) sleep_s(0.02);
    WsClient ui(srv.url("/ws/ui"));
    ui.send_json({{"type", "COMMAND"}, {"cmd_id", 1}, {"action", "START_MISSION"}});
    std::vector<json> first = ui.read_for(1.0);

    // the link drops; two events happen while it is down
    wifi.cut();
    sleep_s(0.1);
    car.push_event("OBSTACLE_STOP", "PURSUIT");
    car.push_event("LOW_BATTERY", "PURSUIT");
    std::vector<json> second = ui.read_for(2.5);              // back-off before reconnecting is 1 s
    json status = srv.get("/status").body;
    json stats = car.call("stats");

    CHECK_EQ(of_type(first, "ack"), json::array({ack(1, true)}));
    CHECK(of_type(first, "telemetry").size() >= 20);          // about 30 Hz
    // TARGET_FOUND comes from START_MISSION; the two events of the outage arrive after the reconnect
    CHECK_EQ(column(events(second), "event"), json::array({"OBSTACLE_STOP", "LOW_BATTERY"}));
    CHECK_EQ(stats.at("reconnects"), 1);
    CHECK_EQ(status.at("validator").at("rejected"), json::object());
}

#endif
