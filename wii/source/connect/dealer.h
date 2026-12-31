#pragma once
#include "../thread.h"
#include "../util.h"
#include <string>
#include <functional>
#include <atomic>
#include <vector>
#include <cstdint>

namespace Connect {

// Maintains a WebSocket connection to wss://dealer.spotify.com.
//
// Protocol:
//   connect  →  server sends {"headers":{"Spotify-Connection-Id":"<id>"},...}
//   client   →  send {"type":"ping"} every 25 s to keep the socket alive
//   server   →  replies {"type":"pong"} and cluster-update messages
//   server   →  sends {"type":"request",...} for player commands (play/pause/seek/…)

class Dealer {
public:
    // Called once (from the Dealer thread) when the connection_id is available.
    using ConnIdCallback = std::function<void(const std::string &connection_id)>;

    // Called for every incoming subscription message (from the Dealer thread).
    // uri     — the hm:// URI from the JSON "uri" field
    // payload — base64-decoded first element of the JSON "payloads" array
    using MessageCallback = std::function<void(const std::string &uri,
                                               const std::vector<uint8_t> &payload)>;

    // Called for incoming player-command requests (from the Dealer thread).
    // message_ident — the hm:// URI identifying the command routing
    // cmd_json      — decoded JSON string with "endpoint", "message_id", etc.
    // Return true to reply {"success":true}, false for {"success":false}.
    using RequestCallback = std::function<bool(const std::string &message_ident,
                                               const std::string &cmd_json)>;

    // Connects to ws_url (a complete wss:// URL, including ?access_token=…) and
    // handles messages until the connection closes or stop() is called.
    // Returns false if it couldn't connect at all.
    bool run(const std::string &ws_url, ConnIdCallback on_conn_id,
             MessageCallback on_message, RequestCallback on_request);
    void stop() { stop_.store(true); }

private:
    std::atomic<bool> stop_{false};
};

} // namespace Connect
