// Part 4: mission history and replay ("HTTP history/replay" in the Server Module Documentation).
//
// This file does not depend on any web library: the server calls these functions from its own
// HTTP and WebSocket handlers.
//
//   GET  /missions                               -> all missions, newest first
//   GET  /missions/{mission_id}                  -> summary of one mission (404 if unknown)
//   WS   /ws/replay/{mission_id}?key=...&speed=1 -> the recorded telemetry, events and link marks, in time
//                                                   order, as the original messages; then the socket closes.
//                                                   speed=2 twice as fast, speed=0 no waiting.
//
// How the server uses it:
//   HttpAnswer a = history.get(path);                 // reply with a.status and a.body.dump()
//
//   ReplayRequest r = history.open_replay(uri, key);  // when a replay WebSocket opens
//   if (r.close_code) close the socket with r.close_code and r.reason;
//   else in its own thread: history.replay(r.mission_id, r.speed, r.max_gap, send_text_function);
#pragma once

#include <atomic>
#include <functional>
#include <string>

#include "storage.h"

namespace sheriff {

constexpr int REPLAY_BAD_REQUEST = 4000;
constexpr int REPLAY_BAD_KEY = 4003;
constexpr int REPLAY_NOT_FOUND = 4004;

struct HttpAnswer {
    int status = 200;
    json body;
};

struct ReplayRequest {
    int close_code = 0;  // 0: go on; otherwise close the WebSocket with this code
    std::string reason;
    long long mission_id = 0;
    double speed = 1.0;    // 0 = as fast as possible
    double max_gap = 2.0;  // longest wait for one gap, seconds of replay time
};

class History {
public:
    explicit History(Storage& storage) : storage_(storage) {}

    // GET /missions and GET /missions/{id}; any other path is 404
    HttpAnswer get(const std::string& path_and_query);

    // Checks a replay WebSocket address: /ws/replay/{id}?key=...&speed=...
    ReplayRequest open_replay(const std::string& uri, const std::string& access_key);

    // Sends the recorded messages in time order as JSON text. send() returns false when the viewer
    // is gone. stop (optional) ends the replay early. Returns how many messages were sent.
    std::size_t replay(long long mission_id, double speed, double max_gap,
                       const std::function<bool(const std::string&)>& send,
                       const std::atomic<bool>* stop = nullptr);

private:
    Storage& storage_;
};

// Small URL helpers, also useful for the server
std::string url_path(const std::string& uri);                                 // "/a/b?x=1" -> "/a/b"
std::string url_query_value(const std::string& uri, const std::string& name);  // percent-decoded, "" if missing

}  // namespace sheriff
