#include "history.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <thread>

namespace sheriff {

namespace {

// "123" -> 123; anything else -> nothing
std::optional<long long> to_id(const std::string& s) {
    if (s.empty() || s.size() > 18 || !std::all_of(s.begin(), s.end(), [](unsigned char ch) { return std::isdigit(ch) != 0; })) return std::nullopt;
    return std::stoll(s);
}

std::string url_decode(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); i++) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                   std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

}  // namespace

std::string url_path(const std::string& uri) { return uri.substr(0, uri.find('?')); }

std::string url_query_value(const std::string& uri, const std::string& name) {
    std::size_t q = uri.find('?');
    if (q == std::string::npos) return "";
    std::string query = uri.substr(q + 1);
    std::size_t pos = 0;
    while (pos <= query.size()) {
        std::size_t amp = query.find('&', pos);
        std::string part = query.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        std::size_t eq = part.find('=');
        if (url_decode(part.substr(0, eq)) == name)
            return eq == std::string::npos ? "" : url_decode(part.substr(eq + 1));
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return "";
}

HttpAnswer History::get(const std::string& path_and_query) {
    std::string path = url_path(path_and_query);
    if (path.size() > 1 && path.back() == '/') path.pop_back();
    if (path == "/missions") return {200, storage_.list_missions()};

    const std::string prefix = "/missions/";
    if (path.rfind(prefix, 0) == 0) {
        auto id = to_id(path.substr(prefix.size()));
        if (id) {
            auto summary = storage_.mission_summary(*id);
            if (summary) return {200, *summary};
        }
        return {404, {{"detail", "mission not found"}}};
    }
    return {404, {{"detail", "Not Found"}}};
}

ReplayRequest History::open_replay(const std::string& uri, const std::string& access_key) {
    ReplayRequest r;
    if (url_query_value(uri, "key") != access_key) {
        r.close_code = REPLAY_BAD_KEY;
        r.reason = "bad key";
        return r;
    }
    const std::string prefix = "/ws/replay/";
    std::string path = url_path(uri);
    auto id = path.rfind(prefix, 0) == 0 ? to_id(path.substr(prefix.size())) : std::nullopt;
    if (!id) {
        r.close_code = REPLAY_BAD_REQUEST;
        r.reason = "bad replay address";
        return r;
    }
    std::string speed = url_query_value(uri, "speed");
    if (!speed.empty()) {
        try {
            std::size_t used = 0;
            r.speed = std::stod(speed, &used);
            if (used != speed.size() || r.speed < 0) throw std::invalid_argument("speed");
        } catch (...) {
            r.close_code = REPLAY_BAD_REQUEST;
            r.reason = "bad speed";
            return r;
        }
    }
    if (!storage_.mission_exists(*id)) {
        r.close_code = REPLAY_NOT_FOUND;
        r.reason = "mission not found";
        return r;
    }
    r.mission_id = *id;
    return r;
}

std::size_t History::replay(long long mission_id, double speed, double max_gap,
                            const std::function<bool(const std::string&)>& send, const std::atomic<bool>* stop) {
    std::size_t sent = 0;
    storage_.replay(
        mission_id,
        [&](const json& msg) {
            if (stop && stop->load()) return false;
            if (!send(msg.dump())) return false;  // the viewer left
            sent++;
            return true;
        },
        speed, max_gap);
    return sent;
}

}  // namespace sheriff
