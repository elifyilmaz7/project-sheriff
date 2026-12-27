#include "test_tools.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include <ixwebsocket/IXGetFreePort.h>
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXWebSocket.h>
#include <ixwebsocket/IXWebSocketServer.h>
#include <sqlite3.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace tools {

double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void sleep_s(double seconds) {
    if (seconds > 0) std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

namespace {

std::chrono::duration<double> secs(double s) { return std::chrono::duration<double>(std::max(0.0, s)); }

std::string number(double x) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%g", x);
    return buf;
}

}  // namespace

// ---------- finding the programs ----------

namespace {
fs::path program_dir;

fs::path from_utf8(const std::string& s) { return fs::u8path(s); }
}  // namespace

void init_programs(const std::string& argv0) {
#ifdef _WIN32
    (void)argv0;
    std::wstring buf(32768, L'\0');
    buf.resize(GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size())));
    program_dir = fs::path(buf).parent_path();
#else
    std::error_code ec;
    fs::path self = fs::read_symlink("/proc/self/exe", ec);   // Linux; other systems use argv[0]
    program_dir = (ec ? fs::absolute(argv0) : self).parent_path();
    std::signal(SIGPIPE, SIG_IGN);                             // writing to a program that ended is not fatal
#endif
}

std::string find_program(const std::string& name) {
    std::vector<fs::path> dirs;
    if (const char* env = std::getenv("SHERIFF_BUILD_DIR"); env && *env)
        dirs = {fs::path(env), fs::path(env) / "Release", fs::path(env) / "Debug"};
    else
        dirs = {program_dir};
    for (const fs::path& d : dirs)
        for (const std::string& file : {name, name + ".exe"})
            if (fs::is_regular_file(d / file)) return (d / file).u8string();
    throw std::runtime_error(name + " is not built (looked in " + dirs[0].u8string() + ")");
}

// ---------- Process ----------

#ifdef _WIN32

struct Process::Impl {
    HANDLE process = nullptr;
    HANDLE in = nullptr;    // we write
    HANDLE out = nullptr;   // we read
    HANDLE err = nullptr;

    static long long read(HANDLE h, char* buf, std::size_t n) {
        DWORD got = 0;
        return ReadFile(h, buf, static_cast<DWORD>(n), &got, nullptr) ? static_cast<long long>(got) : 0;
    }
};

namespace {

std::wstring widen(const std::string& s) { return from_utf8(s).wstring(); }

// Quotes one argument the way Windows programs split their command line
std::string quoted(const std::string& a) {
    if (!a.empty() && a.find_first_of(" \t\"") == std::string::npos) return a;
    std::string out = "\"";
    std::size_t slashes = 0;
    for (char c : a) {
        if (c == '\\') { slashes++; continue; }
        out.append(c == '"' ? slashes * 2 + 1 : slashes, '\\');
        slashes = 0;
        out += c;
    }
    out.append(slashes * 2, '\\');
    return out + "\"";
}

void close_handle(HANDLE& h) {
    if (h) CloseHandle(h);
    h = nullptr;
}

}  // namespace

Process::Process(const std::vector<std::string>& args, bool stderr_to_stdout) : impl_(std::make_unique<Impl>()) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE child_in = nullptr, child_out = nullptr, child_err = nullptr;
    if (!CreatePipe(&child_in, &impl_->in, &sa, 0) || !CreatePipe(&impl_->out, &child_out, &sa, 0) ||
        !CreatePipe(&impl_->err, &child_err, &sa, 0))
        throw std::runtime_error("cannot create pipes");
    // our ends must not be inherited, or the program would never see its stdin close
    for (HANDLE h : {impl_->in, impl_->out, impl_->err}) SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);

    std::string line;
    for (const std::string& a : args) line += (line.empty() ? "" : " ") + quoted(a);
    std::wstring cmd = widen(line);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = child_in;
    si.hStdOutput = child_out;
    si.hStdError = stderr_to_stdout ? child_out : child_err;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    close_handle(child_in);
    close_handle(child_out);
    close_handle(child_err);
    if (!ok) {
        close_handle(impl_->in);
        close_handle(impl_->out);
        close_handle(impl_->err);
        throw std::runtime_error("cannot start " + args.at(0));
    }
    CloseHandle(pi.hThread);
    impl_->process = pi.hProcess;
    out_reader_ = std::thread([this] { read_stdout(); });
    err_reader_ = std::thread([this] { read_stderr(); });
}

bool Process::write_line(const std::string& text) {
    if (!impl_->in) return false;
    std::string data = text + "\n";
    std::size_t done = 0;
    while (done < data.size()) {
        DWORD n = 0;
        if (!WriteFile(impl_->in, data.data() + done, static_cast<DWORD>(data.size() - done), &n, nullptr)) return false;
        done += n;
    }
    return true;
}

void Process::close_stdin() { close_handle(impl_->in); }

bool Process::wait(double timeout_s) {
    if (ended_) return true;
    if (WaitForSingleObject(impl_->process, static_cast<DWORD>(timeout_s * 1000)) != WAIT_OBJECT_0) return false;
    DWORD code = 0;
    GetExitCodeProcess(impl_->process, &code);
    exit_code_ = static_cast<int>(code);
    ended_ = true;
    return true;
}

void Process::terminate() { kill(); }

void Process::kill() {
    if (!running()) return;
    TerminateProcess(impl_->process, 1);
    wait(10);
}

#else

struct Process::Impl {
    pid_t pid = -1;
    int in = -1;    // we write
    int out = -1;   // we read
    int err = -1;

    static long long read(int fd, char* buf, std::size_t n) {
        while (true) {
            ssize_t got = ::read(fd, buf, n);
            if (got >= 0) return got;
            if (errno != EINTR) return 0;
        }
    }
};

namespace {

void make_pipe(int (&fd)[2]) {
    if (::pipe(fd) != 0) throw std::runtime_error("cannot create pipes");
    for (int f : fd) ::fcntl(f, F_SETFD, FD_CLOEXEC);   // other programs must not keep these open
}

void close_fd(int& fd) {
    if (fd >= 0) ::close(fd);
    fd = -1;
}

}  // namespace

Process::Process(const std::vector<std::string>& args, bool stderr_to_stdout) : impl_(std::make_unique<Impl>()) {
    int in[2], out[2], err[2];
    make_pipe(in);
    make_pipe(out);
    make_pipe(err);
    std::vector<char*> argv;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid = ::fork();
    if (pid < 0) throw std::runtime_error("cannot start " + args.at(0));
    if (pid == 0) {
        // the new program: only simple system calls are allowed here (dup2 also clears FD_CLOEXEC)
        ::dup2(in[0], 0);
        ::dup2(out[1], 1);
        ::dup2(stderr_to_stdout ? out[1] : err[1], 2);
        ::signal(SIGPIPE, SIG_DFL);
        ::execv(argv[0], argv.data());
        ::_exit(127);
    }
    ::close(in[0]);
    ::close(out[1]);
    ::close(err[1]);
    impl_->pid = pid;
    impl_->in = in[1];
    impl_->out = out[0];
    impl_->err = err[0];
    out_reader_ = std::thread([this] { read_stdout(); });
    err_reader_ = std::thread([this] { read_stderr(); });
}

bool Process::write_line(const std::string& text) {
    if (impl_->in < 0) return false;
    std::string data = text + "\n";
    std::size_t done = 0;
    while (done < data.size()) {
        ssize_t n = ::write(impl_->in, data.data() + done, data.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += static_cast<std::size_t>(n);
    }
    return true;
}

void Process::close_stdin() { close_fd(impl_->in); }

bool Process::wait(double timeout_s) {
    const double end = now() + timeout_s;
    while (!ended_) {
        int status = 0;
        if (::waitpid(impl_->pid, &status, WNOHANG) == impl_->pid) {
            exit_code_ = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
            ended_ = true;
        } else if (now() >= end) {
            return false;
        } else {
            sleep_s(0.002);
        }
    }
    return true;
}

void Process::terminate() {
    if (running()) ::kill(impl_->pid, SIGTERM);
}

void Process::kill() {
    if (!running()) return;
    ::kill(impl_->pid, SIGKILL);
    wait(10);
}

#endif

Process::~Process() {
    kill();
    join_readers();
    close_stdin();
#ifdef _WIN32
    close_handle(impl_->out);
    close_handle(impl_->err);
    close_handle(impl_->process);
#else
    close_fd(impl_->out);
    close_fd(impl_->err);
#endif
}

bool Process::running() { return !wait(0); }

void Process::join_readers() {
    if (out_reader_.joinable()) out_reader_.join();
    if (err_reader_.joinable()) err_reader_.join();
}

void Process::read_stdout() {
    std::string part;
    char buf[8192];
    while (true) {
        long long n = Impl::read(impl_->out, buf, sizeof buf);
        std::lock_guard<std::mutex> lock(mutex_);
        const double t = now();
        if (n <= 0) {
            if (!part.empty()) lines_.emplace_back(t, part);
            stdout_closed_ = true;
            changed_.notify_all();
            return;
        }
        for (long long i = 0; i < n; i++) {
            if (buf[i] != '\n') {
                part += buf[i];
                continue;
            }
            if (!part.empty() && part.back() == '\r') part.pop_back();
            lines_.emplace_back(t, part);
            part.clear();
        }
        changed_.notify_all();
    }
}

void Process::read_stderr() {
    char buf[8192];
    while (true) {
        long long n = Impl::read(impl_->err, buf, sizeof buf);
        if (n <= 0) return;
        std::lock_guard<std::mutex> lock(mutex_);
        stderr_.append(buf, static_cast<std::size_t>(n));
    }
}

std::optional<std::string> Process::read_line(double timeout_s) {
    std::unique_lock<std::mutex> lock(mutex_);
    changed_.wait_for(lock, secs(timeout_s), [&] { return next_line_ < lines_.size() || stdout_closed_; });
    if (next_line_ >= lines_.size()) return std::nullopt;
    return lines_[next_line_++].second;
}

std::vector<std::pair<double, std::string>> Process::lines() {
    std::lock_guard<std::mutex> lock(mutex_);
    return lines_;
}

std::string Process::stderr_text() {
    std::lock_guard<std::mutex> lock(mutex_);
    return stderr_;
}

RunResult run_program(const std::string& name, const std::vector<std::string>& args, double timeout_s) {
    std::vector<std::string> cmd = {find_program(name)};
    cmd.insert(cmd.end(), args.begin(), args.end());
    Process p(cmd);
    if (!p.wait(timeout_s)) throw std::runtime_error(name + " did not finish in time");
    p.join_readers();
    RunResult r;
    r.code = p.exit_code();
    for (const auto& line : p.lines()) r.out += line.second + "\n";
    r.err = p.stderr_text();
    return r;
}

// ---------- JsonProgram ----------

JsonProgram::JsonProgram(const std::vector<std::string>& args) : proc_(args) {}

JsonProgram::~JsonProgram() { quit(); }

json JsonProgram::call(const std::string& cmd, json args) {
    args["cmd"] = cmd;
    proc_.write_line(args.dump());
    std::optional<std::string> line = proc_.read_line(20);
    if (!line) throw std::runtime_error("the program did not answer '" + cmd + "': " + proc_.stderr_text());
    json answer = json::parse(*line);
    if (answer.contains("error")) throw std::runtime_error(answer["error"].get<std::string>());
    return answer;
}

void JsonProgram::quit() {
    if (!proc_.running()) return;
    proc_.write_line(R"({"cmd": "quit"})");
    proc_.close_stdin();
    if (!proc_.wait(10)) proc_.kill();
}

// ---------- mock_sheriff ----------

const Scenario FAST = {{"PATROL", 0.2}, {"ACQUIRE", 0.2}, {"PURSUIT", 0.3}, {"LOST", 0.2}, {"ACQUIRE", 0.1},
                       {"PURSUIT", 0.2}, {"APPROACH", 0.2}, {"ALIGN", 0.1}, {"DOCUMENT", 0.2}, {"NOTIFY", 0.2}};

namespace {

std::vector<std::string> mock_command(const std::string& url, const MockOptions& o) {
    std::vector<std::string> cmd = {find_program("mock_sheriff"), "--url", url, "--status-json", "--control-stdin",
                                    "--rate", number(o.rate_hz), "--seed", std::to_string(o.seed)};
    if (!o.scenario.empty()) {
        std::string s;
        for (const auto& [phase, seconds] : o.scenario) s += (s.empty() ? "" : ",") + phase + ":" + number(seconds);
        cmd.insert(cmd.end(), {"--scenario", s});
    }
    if (o.auto_start) cmd.push_back("--auto-start");
    cmd.insert(cmd.end(), o.more.begin(), o.more.end());
    return cmd;
}

}  // namespace

MockProcess::MockProcess(const std::string& url, const MockOptions& options) : proc_(mock_command(url, options)) {
    std::optional<std::string> first = proc_.read_line(5);
    if (!first) throw std::runtime_error("mock_sheriff did not start: " + proc_.stderr_text());
    if (!json::parse(*first).contains("started")) throw std::runtime_error("unexpected output: " + *first);
    started_at_ = proc_.lines().front().first;
}

const json& MockProcess::stop() {
    if (!final_.is_null()) return final_;
    if (proc_.running()) {
        proc_.write_line("quit");
        proc_.close_stdin();
        if (!proc_.wait(10)) proc_.kill();
    }
    proc_.join_readers();
    for (const auto& line : proc_.lines()) {
        json j = json::parse(line.second, nullptr, false);
        if (j.is_object() && j.contains("final")) final_ = j["final"];
    }
    if (final_.is_null()) throw std::runtime_error("mock_sheriff gave no final state: " + proc_.stderr_text());
    return final_;
}

// ---------- WebSocket ----------

struct WsConn::State {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::pair<double, std::string>> msgs;
    std::size_t next = 0;
    bool open = false;
    bool closed = false;
    int close_code = 0;
    int http_status = 0;
    std::function<bool(const std::string&)> send;   // false if the message could not be sent

    void on_message(const ix::WebSocketMessagePtr& m) {
        std::lock_guard<std::mutex> lock(mutex);
        switch (m->type) {
            case ix::WebSocketMessageType::Message: msgs.emplace_back(now(), m->str); break;
            case ix::WebSocketMessageType::Open: open = true; break;
            case ix::WebSocketMessageType::Close:
                closed = true;
                close_code = m->closeInfo.code;
                break;
            case ix::WebSocketMessageType::Error:
                closed = true;
                http_status = m->errorInfo.http_status;
                break;
            default: return;
        }
        changed.notify_all();
    }
};

void WsConn::send(const std::string& text) {
    std::function<bool(const std::string&)> send_fn;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->closed) send_fn = state_->send;
    }
    if (!send_fn || !send_fn(text)) throw std::runtime_error("the WebSocket connection is closed");
}

std::optional<std::string> WsConn::recv(double timeout_s) {
    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->changed.wait_for(lock, secs(timeout_s), [&] { return state_->next < state_->msgs.size() || state_->closed; });
    if (state_->next >= state_->msgs.size()) return std::nullopt;
    return state_->msgs[state_->next++].second;
}

bool WsConn::closed() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->closed && state_->next >= state_->msgs.size();
}

int WsConn::close_code() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->close_code;
}

std::vector<json> WsConn::read_for(double seconds) {
    std::vector<json> out;
    const double end = now() + seconds;
    for (double left = seconds; left > 0; left = end - now()) {
        std::optional<std::string> raw = recv(left);
        if (!raw) break;
        out.push_back(json::parse(*raw));
    }
    return out;
}

std::vector<std::pair<double, json>> WsConn::of(const std::string& type, const json& match, double after) {
    std::vector<std::pair<double, std::string>> all;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        all = state_->msgs;
    }
    std::vector<std::pair<double, json>> out;
    for (const auto& [t, raw] : all) {
        if (t < after) continue;
        json m = json::parse(raw);
        if (m.at("type") != type) continue;
        bool same = true;
        for (const auto& [k, v] : match.items()) same = same && m.contains(k) && m[k] == v;
        if (same) out.emplace_back(t, std::move(m));
    }
    return out;
}

std::vector<json> WsConn::messages_of(const std::string& type, const json& match) {
    std::vector<json> out;
    for (auto& found : of(type, match)) out.push_back(std::move(found.second));
    return out;
}

std::pair<double, json> WsConn::wait(const std::string& type, const json& match, double timeout_s, double after) {
    const double end = now() + timeout_s;
    while (now() < end) {
        auto found = of(type, match, after);
        if (!found.empty()) return found.front();
        sleep_s(0.01);
    }
    throw std::runtime_error("no " + type + " " + match.dump() + " within " + number(timeout_s) + " s");
}

Rejected::Rejected(int http_status)
    : std::runtime_error("connection rejected with HTTP " + std::to_string(http_status)), status(http_status) {}

WsClient::WsClient(const std::string& url, double timeout_s) : ws_(std::make_unique<ix::WebSocket>()) {
    state_ = std::make_shared<State>();
    ix::WebSocket* ws = ws_.get();
    state_->send = [ws](const std::string& text) { return ws->send(text).success; };
    ws_->setUrl(url);
    ws_->disableAutomaticReconnection();
    ws_->disablePerMessageDeflate();
    ws_->setHandshakeTimeout(static_cast<int>(std::ceil(timeout_s)));
    std::shared_ptr<State> st = state_;
    ws_->setOnMessageCallback([st](const ix::WebSocketMessagePtr& m) { st->on_message(m); });
    ws_->start();
    bool open;
    int status;
    {
        std::unique_lock<std::mutex> lock(st->mutex);
        st->changed.wait_for(lock, secs(timeout_s + 1), [&] { return st->open || st->closed; });
        open = st->open;
        status = st->http_status;
    }
    if (!open) {
        ws_->stop();
        throw Rejected(status);
    }
}

WsClient::~WsClient() {
    ws_->stop();
}

struct WsServer::Accepted {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<std::shared_ptr<WsConn>> conns;
    std::size_t next = 0;
};

namespace {

// The server side of one connection
class AcceptedConn : public WsConn {
public:
    explicit AcceptedConn(std::weak_ptr<ix::WebSocket> ws) {
        state_ = std::make_shared<State>();
        state_->send = [ws](const std::string& text) {
            std::shared_ptr<ix::WebSocket> s = ws.lock();
            return s && s->send(text).success;
        };
    }
    std::shared_ptr<State> state() { return state_; }
};

}  // namespace

int free_port() { return ix::getFreePort(); }

WsServer::WsServer(int port) : port_(port ? port : free_port()), accepted_(std::make_shared<Accepted>()) {
    server_ = std::make_unique<ix::WebSocketServer>(port_, "127.0.0.1");
    server_->disablePerMessageDeflate();
    std::shared_ptr<Accepted> acc = accepted_;
    server_->setOnConnectionCallback(
        [acc](std::weak_ptr<ix::WebSocket> weak, std::shared_ptr<ix::ConnectionState>) {
            auto conn = std::make_shared<AcceptedConn>(weak);
            if (auto ws = weak.lock())
                ws->setOnMessageCallback([acc, conn](const ix::WebSocketMessagePtr& m) {
                    conn->state()->on_message(m);
                    if (m->type != ix::WebSocketMessageType::Open) return;
                    std::lock_guard<std::mutex> lock(acc->mutex);
                    acc->conns.push_back(conn);
                    acc->changed.notify_all();
                });
        });
    std::pair<bool, std::string> ok = server_->listen();
    if (!ok.first) throw std::runtime_error("test server: " + ok.second);
    server_->start();
}

WsServer::~WsServer() { server_->stop(); }

std::string WsServer::url(const std::string& path) const { return "ws://127.0.0.1:" + std::to_string(port_) + path; }

std::shared_ptr<WsConn> WsServer::try_accept(double timeout_s) {
    std::unique_lock<std::mutex> lock(accepted_->mutex);
    accepted_->changed.wait_for(lock, secs(timeout_s), [&] { return accepted_->next < accepted_->conns.size(); });
    if (accepted_->next >= accepted_->conns.size()) return nullptr;
    return accepted_->conns[accepted_->next++];
}

std::shared_ptr<WsConn> WsServer::accept(double timeout_s) {
    std::shared_ptr<WsConn> conn = try_accept(timeout_s);
    if (!conn) throw std::runtime_error("no vehicle connected within " + number(timeout_s) + " s");
    return conn;
}

// ---------- sheriff_server ----------

const std::string ServerProcess::KEY = "test-key";

ServerProcess::ServerProcess(const std::string& db_path, int throttle) : port_(free_port()) {
    proc_ = std::make_unique<Process>(
        std::vector<std::string>{find_program("sheriff_server"), "--port", std::to_string(port_), "--key", KEY, "--db",
                                 db_path, "--throttle", std::to_string(throttle)},
        true);
    const double end = now() + 10;
    while (now() < end) {
        if (!proc_->running()) {
            proc_->join_readers();
            throw std::runtime_error("sheriff_server stopped:\n" + log());
        }
        try {
            if (get("/health").status == 200) return;
        } catch (const std::runtime_error&) {
            // not listening yet
        }
        sleep_s(0.05);
    }
    throw std::runtime_error("sheriff_server did not start:\n" + log());
}

ServerProcess::~ServerProcess() {
    proc_->terminate();   // like Ctrl+C: the server closes the database cleanly
    if (!proc_->wait(10)) proc_->kill();
}

std::string ServerProcess::url(const std::string& path, const std::optional<std::string>& key) const {
    std::string u = "ws://127.0.0.1:" + std::to_string(port_) + path;
    if (key) u += (path.find('?') == std::string::npos ? "?key=" : "&key=") + *key;
    return u;
}

HttpReply ServerProcess::get(const std::string& path) {
    ix::HttpClient client;
    ix::HttpRequestArgsPtr args = client.createRequest();
    args->connectTimeout = 5;
    args->transferTimeout = 5;
    ix::HttpResponsePtr r = client.get("http://127.0.0.1:" + std::to_string(port_) + path, args);
    if (r->errorCode != ix::HttpErrorCode::Ok) throw std::runtime_error("GET " + path + ": " + r->errorMsg);
    json body = json::parse(r->body, nullptr, false);
    return {r->statusCode, body.is_discarded() ? json(r->body) : body};
}

std::vector<std::string> ServerProcess::commands_logged() {
    std::vector<std::string> out;
    for (const auto& line : proc_->lines())
        if (line.second.rfind("[CMD] sent", 0) == 0) out.push_back(line.second);
    return out;
}

std::string ServerProcess::log() {
    std::string out;
    for (const auto& line : proc_->lines()) out += line.second + "\n";
    return out;
}

// ---------- files and database ----------

TempDir::TempDir() {
    static std::atomic<int> counter{0};
#ifdef _WIN32
    const long long pid = static_cast<long long>(GetCurrentProcessId());
#else
    const long long pid = static_cast<long long>(::getpid());
#endif
    fs::path p = fs::temp_directory_path() /
                 ("sheriff_test_" + std::to_string(pid) + "_" + std::to_string(counter++));
    fs::remove_all(p);
    fs::create_directories(p);
    path_ = p.u8string();
}

TempDir::~TempDir() {
    std::error_code ec;   // a file that is still in use must not end the test run
    fs::remove_all(from_utf8(path_), ec);
}

std::string TempDir::file(const std::string& name) const { return (from_utf8(path_) / name).u8string(); }

Db::Db(const std::string& path) {
    if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
        std::string msg = sqlite3_errmsg(db_);
        sqlite3_close(db_);
        throw std::runtime_error("cannot open " + path + ": " + msg);
    }
    sqlite3_busy_timeout(db_, 5000);
}

Db::~Db() { sqlite3_close(db_); }

std::vector<std::vector<json>> Db::rows(const std::string& sql) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &st, nullptr) != SQLITE_OK)
        throw std::runtime_error(std::string("SQL: ") + sqlite3_errmsg(db_) + ": " + sql);
    std::vector<std::vector<json>> out;
    int rc;
    while ((rc = sqlite3_step(st)) == SQLITE_ROW) {
        std::vector<json> row;
        for (int i = 0; i < sqlite3_column_count(st); i++) {
            switch (sqlite3_column_type(st, i)) {
                case SQLITE_INTEGER: row.push_back(static_cast<std::int64_t>(sqlite3_column_int64(st, i))); break;
                case SQLITE_FLOAT: row.push_back(sqlite3_column_double(st, i)); break;
                case SQLITE_NULL: row.push_back(nullptr); break;
                default: row.push_back(std::string(reinterpret_cast<const char*>(sqlite3_column_text(st, i))));
            }
        }
        out.push_back(std::move(row));
    }
    std::string msg = sqlite3_errmsg(db_);
    sqlite3_finalize(st);
    if (rc != SQLITE_DONE) throw std::runtime_error("SQL: " + msg + ": " + sql);
    return out;
}

json Db::value(const std::string& sql) {
    auto r = rows(sql);
    if (r.empty()) throw std::runtime_error("no row: " + sql);
    return r[0].at(0);
}

void Db::exec(const std::string& sql) { rows(sql); }

long long count(const std::string& db_path, const std::string& table, const std::string& where) {
    return Db(db_path).value("SELECT COUNT(*) FROM " + table + " WHERE " + where).get<long long>();
}

Store::Store(const std::string& path, sheriff::StorageOptions options) : storage(path, options), history(storage) {
    storage.start();
}

Store::~Store() { storage.stop(); }

sheriff::Result Store::ingest(const std::string& raw) {
    sheriff::Result r = validator.check_vehicle(raw);
    if (r.ok && r.msg_type == "telemetry") storage.put_telemetry(r.message);
    if (r.ok && r.msg_type == "event") storage.put_event(r.message);
    return r;
}

std::pair<std::vector<json>, double> Store::replay(long long mission_id, double speed, double max_gap) {
    std::vector<json> msgs;
    const double t0 = now();
    history.replay(mission_id, speed, max_gap, [&](const std::string& text) {
        msgs.push_back(json::parse(text));
        return true;
    });
    return {msgs, now() - t0};
}

// ---------- messages ----------

json tel(long long seq, double t, const json& changes) {
    json m = {{"type", "telemetry"}, {"source", "sim"}, {"seq", seq}, {"t", t}, {"phase", "PATROL"},
              {"visible", false}, {"pan_deg", 0.0}, {"wheel_l", 50.0}, {"wheel_r", 50.0},
              {"motors_m4", json::array({50.0, 50.0, 50.0, 50.0})}, {"tof", json::array({nullptr, 800, nullptr})},
              {"battery_v", 12.0}, {"wd", 0}, {"capture_count_s", 0}};
    m.update(changes);
    return m;
}

json evt(long long seq, double t, const std::string& name, const std::string& phase, const json& data) {
    json m = {{"type", "event"}, {"source", "sim"}, {"seq", seq}, {"t", t}, {"event", name}, {"phase", phase}};
    m["data"] = data;
    return m;
}

double round_to(double x, int digits) {
    const double f = std::pow(10.0, digits);
    return std::round(x * f) / f;
}

std::vector<json> of_type(const std::vector<json>& msgs, const std::string& type) {
    std::vector<json> out;
    for (const json& m : msgs)
        if (m.at("type") == type) out.push_back(m);
    return out;
}

std::vector<json> events(const std::vector<json>& msgs, const std::string& name) {
    std::vector<json> out;
    for (const json& m : of_type(msgs, "event"))
        if (name.empty() || m.at("event") == name) out.push_back(m);
    return out;
}

std::vector<json> column(const std::vector<json>& msgs, const std::string& field) {
    std::vector<json> out;
    for (const json& m : msgs) out.push_back(m.at(field));
    return out;
}

const json& last(const std::vector<json>& msgs) {
    if (msgs.empty()) throw std::runtime_error("no message to look at");
    return msgs.back();
}

bool is_sorted(const std::vector<json>& values) { return std::is_sorted(values.begin(), values.end()); }

}  // namespace tools
