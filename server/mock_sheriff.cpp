// Fake SHERIFF vehicle for testing the server without the real car.
// It connects to the server like the vehicle link does and sends telemetry (30 Hz), events and
// heartbeats (1 Hz). It answers commands with ack and ping with pong. Faults can be switched on to
// test the server: lost packets, bad seq, wrong values, silence, missing or late acks, disconnects.
//
//   mock_sheriff                                  normal vehicle, waits for START_MISSION from the server
//   mock_sheriff --auto-start                     starts the mission by itself
//   mock_sheriff --drop 0.1 --no-ack STOP --silence-after 10 --silence-for 4
//   mock_sheriff --help                           all options
//
// The access key comes from the SHERIFF_KEY environment variable (or put it in --url).
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include <ixwebsocket/IXNetSystem.h>

#include "mock_sheriff.h"

using sheriff::json;
using namespace sheriff_mock;

namespace {

// ---------- command line ----------
const char* HELP = R"(mock_sheriff: fake SHERIFF vehicle

  --url URL                 server address (default ws://localhost:8000/ws/vehicle?key=$SHERIFF_KEY)
  --rate HZ                 telemetry per second (30)
  --source sim|sheriff      source field (sim)
  --auto-start              start the mission without waiting for START_MISSION
  --scenario LIST           e.g. PATROL:3,ACQUIRE:1,PURSUIT:4,LOST:1,ACQUIRE:1
  --duration S              quit after this many seconds
  --seed N                  random seed
  --battery-drain V         volts per second (0.005)
  --low-battery-v V         LOW_BATTERY below this voltage (10.5)
  --drop P                  0..1 chance to lose telemetry
  --skip-seq N              never send this telemetry seq (repeat for more)
  --bad-seq-every N         every Nth telemetry repeats the previous seq
  --bad-phase-every N       every Nth telemetry has an unknown phase
  --out-of-range-every N    every Nth telemetry has battery_v out of range
  --silence-after S         stop sending and answering after S seconds ...
  --silence-for S           ... for S seconds (default: forever)
  --no-ack NAME             never ack START_MISSION, STOP, TUNE_PARAMS or SERVO_OVERRIDE (repeat for more)
  --reject NAME             ack with ok=false and do nothing (repeat for more)
  --ack-delay S             wait before sending acks
  --pong-delay S            wait before sending pongs
  --disconnect-at S         close the connection at S seconds (repeat for more)
  --reconnect-delay S       wait before connecting again (0.5)
  --reset-seq-on-reconnect  start seq from 0 after a reconnect
  --status-json             print status lines (and the final state) as JSON
  --control-stdin           quit when stdin closes or a line says "quit"
  --dump-defaults           print the default scenario and limits as JSON and exit
)";

Settings parse_args(int argc, char** argv) {
    Settings s;
    std::vector<std::string> a(argv + 1, argv + argc);
    for (std::size_t i = 0; i < a.size(); i++) {
        const std::string& k = a[i];
        auto val = [&]() -> std::string {
            if (i + 1 >= a.size()) throw std::invalid_argument(k + " needs a value");
            return a[++i];
        };
        auto num = [&]() { return std::stod(val()); };
        auto whole = [&]() { return std::stoll(val()); };
        Faults& f = s.faults;
        if (k == "--help" || k == "-h") { std::cout << HELP; std::exit(0); }
        else if (k == "--url") s.url = val();
        else if (k == "--rate") s.rate_hz = num();
        else if (k == "--source") { s.source = val(); if (s.source != "sim" && s.source != "sheriff") throw std::invalid_argument("--source must be sim or sheriff"); }
        else if (k == "--auto-start") s.auto_start = true;
        else if (k == "--scenario") s.scenario = parse_scenario(val());
        else if (k == "--duration") s.duration = num();
        else if (k == "--seed") s.seed = static_cast<unsigned>(whole());
        else if (k == "--battery-drain") s.battery_drain = num();
        else if (k == "--low-battery-v") s.low_battery_v = num();
        else if (k == "--drop") f.drop = num();
        else if (k == "--skip-seq") f.skip_seqs.insert(whole());
        else if (k == "--bad-seq-every") f.bad_seq_every = static_cast<int>(whole());
        else if (k == "--bad-phase-every") f.bad_phase_every = static_cast<int>(whole());
        else if (k == "--out-of-range-every") f.out_of_range_every = static_cast<int>(whole());
        else if (k == "--silence-after") f.silence_after = num();
        else if (k == "--silence-for") f.silence_for = num();
        else if (k == "--no-ack") f.no_ack.insert(val());
        else if (k == "--reject") f.reject.insert(val());
        else if (k == "--ack-delay") f.ack_delay = num();
        else if (k == "--pong-delay") f.pong_delay = num();
        else if (k == "--disconnect-at") f.disconnect_at.push_back(num());
        else if (k == "--reconnect-delay") f.reconnect_delay = num();
        else if (k == "--reset-seq-on-reconnect") f.reset_seq_on_reconnect = true;
        else if (k == "--status-json") s.status_json = true;
        else if (k == "--control-stdin") s.control_stdin = true;
        else if (k == "--dump-defaults") {
            json sc = json::array();
            for (const auto& [p, sec] : DEFAULT_SCENARIO) sc.push_back({p, sec});
            std::cout << json{{"scenario", sc}, {"lockout_v", LOCKOUT_V}, {"low_battery_v", LOW_BATTERY_V},
                              {"capture_dist_m", CAPTURE_DIST_M}, {"rate_hz", 30}, {"url", default_url()}}.dump()
                      << std::endl;
            std::exit(0);
        } else throw std::invalid_argument("unknown option " + k + " (see --help)");
    }
    if (s.rate_hz <= 0) throw std::invalid_argument("--rate must be > 0");
    std::sort(s.faults.disconnect_at.begin(), s.faults.disconnect_at.end());
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    Settings settings;
    try {
        settings = parse_args(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "mock_sheriff: " << e.what() << "\n";
        return 2;
    }
    ix::initNetSystem();
    std::atomic<bool> quit{false};
    std::thread stdin_watch;
    if (settings.control_stdin) {
        stdin_watch = std::thread([&quit] {
            std::string line;
            while (std::getline(std::cin, line))
                if (line.rfind("quit", 0) == 0) break;
            quit = true;
        });
        stdin_watch.detach();
    }
    if (settings.status_json) std::cout << json{{"started", true}, {"url", settings.url}}.dump() << std::endl;
    else std::cout << "fake vehicle -> " << settings.url << "   (Ctrl+C to quit)" << std::endl;

    MockSheriff car(settings);
    car.run(quit);
    ix::uninitNetSystem();
    return 0;
}
