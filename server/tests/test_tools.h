// Helpers of the C++ server tests: running the compiled programs, WebSocket server and clients, SQLite,
// and the messages the tests send.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../history.h"
#include "../storage.h"
#include "../validator.h"

namespace ix {
class WebSocket;
class WebSocketServer;
}  // namespace ix

namespace tools {

using sheriff::json;

double now();                    // seconds, steady clock
void sleep_s(double seconds);

// ---------- the compiled programs ----------

void init_programs(const std::string& argv0);         // remembers where server_tests is
std::string find_program(const std::string& name);    // throws if it is not built

// One running program with its stdin, stdout and stderr connected to the test
class Process {
public:
    explicit Process(const std::vector<std::string>& args, bool stderr_to_stdout = false);
    ~Process();                                       // kills it if it is still running
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;

    bool write_line(const std::string& text);         // false if the program is gone
    void close_stdin();
    bool running();
    bool wait(double timeout_s);                      // false if it is still running
    int exit_code() const { return exit_code_; }
    void terminate();                                 // asks it to end (on Windows it ends at once)
    void kill();                                      // ends at once, like a crash
    void join_readers();                              // after it ended: all its output is there

    // The next line of stdout; nothing if there is none in time or the program ended
    std::optional<std::string> read_line(double timeout_s);
    std::vector<std::pair<double, std::string>> lines();  // all stdout lines so far with their arrival time
    std::string stderr_text();

private:
    struct Impl;
    void read_stdout();
    void read_stderr();

    std::unique_ptr<Impl> impl_;
    int exit_code_ = -1;
    bool ended_ = false;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::pair<double, std::string>> lines_;
    std::size_t next_line_ = 0;
    bool stdout_closed_ = false;
    std::string stderr_;
    std::thread out_reader_;
    std::thread err_reader_;
};

// Runs a program until it ends
struct RunResult {
    int code = -1;
    std::string out, err;
};
RunResult run_program(const std::string& name, const std::vector<std::string>& args, double timeout_s = 10);

// A program that answers every JSON line on stdin with one JSON line on stdout
// (sheriff_cli and sheriff_vehicle --control-stdin)
class JsonProgram {
public:
    explicit JsonProgram(const std::vector<std::string>& args);
    ~JsonProgram();                                   // quits it
    json call(const std::string& cmd, json args = json::object());   // throws on an "error" answer
    void quit();
    void kill() { proc_.kill(); }

private:
    Process proc_;
};

// ---------- mock_sheriff: the fake vehicle ----------

using Scenario = std::vector<std::pair<std::string, double>>;

// Every phase once, short so the tests are fast (about 2 s)
extern const Scenario FAST;

// The settings the tests use; the names are the command line options of mock_sheriff
struct MockOptions {
    double rate_hz = 50;
    int seed = 1;
    Scenario scenario;
    bool auto_start = false;
    std::vector<std::string> more;   // other options as they are, e.g. {"--drop", "0.3"}
};

class MockProcess {
public:
    MockProcess(const std::string& url, const MockOptions& options);
    double started_at() const { return started_at_; }  // now() when the vehicle clock started (about t = 0)
    const json& stop();                                // quits it and gives its final state (stats, commands ...)

private:
    Process proc_;
    double started_at_ = 0;
    json final_;
};

// ---------- WebSocket ----------

// One end of a WebSocket connection. All received messages are kept with their arrival time.
class WsConn {
public:
    struct State;                                      // shared with the network thread
    virtual ~WsConn() = default;

    void send(const std::string& text);                // throws if the connection is closed
    void send_json(const json& msg) { send(msg.dump()); }

    std::optional<std::string> recv(double timeout_s); // the next message; nothing on timeout or when closed
    bool closed();                                     // closed and every message was read
    std::vector<json> read_for(double seconds);        // messages received in `seconds` (or until it closes)
    int close_code();

    // All messages of one type so far, with arrival times. match: fields that must have these values
    std::vector<std::pair<double, json>> of(const std::string& type, const json& match = json::object(),
                                            double after = 0);
    std::vector<json> messages_of(const std::string& type, const json& match = json::object());
    // Waits until a matching message has arrived; throws if there is none in time
    std::pair<double, json> wait(const std::string& type, const json& match = json::object(),
                                 double timeout_s = 3.0, double after = 0);

protected:
    std::shared_ptr<State> state_;
};

// The server did not accept the WebSocket connection
struct Rejected : std::runtime_error {
    explicit Rejected(int http_status);
    int status;
};

// Connects like the UI or the digital twin; throws Rejected if the server says no
class WsClient : public WsConn {
public:
    explicit WsClient(const std::string& url, double timeout_s = 5.0);
    ~WsClient() override;

private:
    std::unique_ptr<ix::WebSocket> ws_;
};

// A test server on this computer; the vehicle programs connect to it like to the real server
class WsServer {
public:
    explicit WsServer(int port = 0);                   // 0: a free port
    ~WsServer();
    int port() const { return port_; }
    std::string url(const std::string& path = "/ws/vehicle?key=test-key") const;
    std::shared_ptr<WsConn> accept(double timeout_s = 5.0);      // the next connection; throws if none in time
    std::shared_ptr<WsConn> try_accept(double timeout_s);        // same, nullptr if none in time

private:
    struct Accepted;
    int port_ = 0;
    std::shared_ptr<Accepted> accepted_;
    std::unique_ptr<ix::WebSocketServer> server_;
};

int free_port();

// ---------- sheriff_server: the real server ----------

struct HttpReply {
    int status = 0;
    json body;
};

// One sheriff_server on a free port with its own database
class ServerProcess {
public:
    static const std::string KEY;
    explicit ServerProcess(const std::string& db_path, int throttle = 1);
    ~ServerProcess();
    int port() const { return port_; }
    std::string url(const std::string& path, const std::optional<std::string>& key = KEY) const;
    HttpReply get(const std::string& path);
    std::vector<std::string> commands_logged();        // the "[CMD] sent ..." lines
    std::string log();

private:
    int port_;
    std::unique_ptr<Process> proc_;
};

// ---------- files and database ----------

// A new empty folder, deleted at the end of the test
class TempDir {
public:
    TempDir();
    ~TempDir();
    std::string file(const std::string& name) const;

private:
    std::string path_;
};

// A second connection to the database, to see what is really in the file
class Db {
public:
    explicit Db(const std::string& path);
    ~Db();
    Db(const Db&) = delete;
    Db& operator=(const Db&) = delete;
    std::vector<std::vector<json>> rows(const std::string& sql);
    json value(const std::string& sql);                // the first column of the first row
    void exec(const std::string& sql);

private:
    ::sqlite3* db_ = nullptr;
};
long long count(const std::string& db_path, const std::string& table, const std::string& where = "1=1");

// Storage + History + Validator, used like the server uses them
class Store {
public:
    explicit Store(const std::string& path, sheriff::StorageOptions options = {});
    ~Store();
    sheriff::Storage storage;
    sheriff::History history;
    sheriff::Validator validator;

    // what the server does with a vehicle message: validate, then store
    sheriff::Result ingest(const std::string& raw);
    // speed 0: no waiting. Gives the messages and the seconds it took.
    std::pair<std::vector<json>, double> replay(long long mission_id, double speed = 0, double max_gap = 2.0);
};

// ---------- messages ----------

// A valid telemetry message in PATROL (schemas.h); `changes` replaces or adds fields
json tel(long long seq, double t, const json& changes = json::object());
json evt(long long seq, double t, const std::string& name = "TARGET_FOUND", const std::string& phase = "ACQUIRE",
         const json& data = nullptr);
double round_to(double x, int digits);
std::vector<json> of_type(const std::vector<json>& msgs, const std::string& type);
std::vector<json> events(const std::vector<json>& msgs, const std::string& name = "");
// One field of every message, e.g. column(msgs, "seq")
std::vector<json> column(const std::vector<json>& msgs, const std::string& field);
bool is_sorted(const std::vector<json>& values);
const json& last(const std::vector<json>& msgs);      // throws if there are none

}  // namespace tools
