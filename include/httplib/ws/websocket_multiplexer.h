#ifndef CPPHTTPLIB_WS_WEBSOCKET_MULTIPLEXER_H
#define CPPHTTPLIB_WS_WEBSOCKET_MULTIPLEXER_H

#include "httplib/core/config.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace httplib {

namespace ws {

/**
 * Channel identifier type.
 * Channel 0 is reserved as the control channel for open/close signaling.
 */
using ChannelId = uint32_t;

/**
 * Callback type for multiplexed messages.
 */
using ChannelMessageHandler =
    std::function<void(ChannelId channel, const std::string &msg,
                       Opcode opcode)>;

/**
 * WebSocketMultiplexer — application-layer multiplexing over a single
 * WebSocket connection.
 *
 * Protocol:
 *   Each WebSocket frame carries:
 *     [4 bytes: channel_id (big-endian uint32)] [payload bytes]
 *
 *   Channel 0 is the control channel:
 *     OPEN_CHANNEL:  [0x01] [4 bytes: channel_id]
 *     CLOSE_CHANNEL: [0x02] [4 bytes: channel_id]
 *
 * Note: This is a non-standard extension. Both endpoints must agree to use
 * this protocol.
 *
 * Usage:
 * @code
 *   httplib::ws::WebSocketClient client("ws://localhost:8080/ws");
 *   client.connect();
 *
 *   httplib::ws::WebSocketMultiplexer mux(client);
 *
 *   auto ch1 = mux.open_channel();
 *   auto ch2 = mux.open_channel();
 *
 *   mux.on_message([](httplib::ws::ChannelId ch,
 *                     const std::string &msg,
 *                     httplib::ws::Opcode op) {
 *     std::cout << "Channel " << ch << ": " << msg << "\n";
 *   });
 *
 *   mux.start_dispatch();  // starts background dispatch thread
 *
 *   mux.send(ch1, "hello on channel 1");
 *   mux.send(ch2, "hello on channel 2");
 *
 *   // ...
 *   mux.stop_dispatch();
 *   mux.close_channel(ch1);
 *   mux.close_channel(ch2);
 * @endcode
 */
class WebSocketMultiplexer {
public:
  // Control channel opcodes
  static constexpr uint8_t CTRL_OPEN_CHANNEL = 0x01;
  static constexpr uint8_t CTRL_CLOSE_CHANNEL = 0x02;
  static constexpr ChannelId CONTROL_CHANNEL = 0;

  /**
   * Construct a multiplexer over a client-side WebSocket connection.
   */
  explicit WebSocketMultiplexer(WebSocketClient &client)
      : ws_client_(&client) {}

  /**
   * Construct a multiplexer over a server-side WebSocket.
   */
  explicit WebSocketMultiplexer(WebSocket &server_ws) : ws_(&server_ws) {}

  ~WebSocketMultiplexer() { stop_dispatch(); }

  // Non-copyable
  WebSocketMultiplexer(const WebSocketMultiplexer &) = delete;
  WebSocketMultiplexer &operator=(const WebSocketMultiplexer &) = delete;

  // ------------------------------------------------------------------
  // Channel management
  // ------------------------------------------------------------------

  /**
   * Open a new logical channel.
   * Sends an OPEN_CHANNEL control message to the remote endpoint.
   * @return the newly assigned channel ID (always > 0).
   */
  ChannelId open_channel() {
    ChannelId id = next_channel_id_.fetch_add(1, std::memory_order_relaxed);
    {
      std::lock_guard<std::mutex> lock(channels_mutex_);
      open_channels_.insert(id);
    }

    // Send control message: [CTRL_OPEN_CHANNEL] [4-byte channel_id]
    std::string ctrl(5, '\0');
    ctrl[0] = static_cast<char>(CTRL_OPEN_CHANNEL);
    encode_u32(&ctrl[1], id);
    send_raw(CONTROL_CHANNEL, ctrl);

    // Fire local callback
    std::lock_guard<std::mutex> lock(cb_mutex_);
    if (channel_open_handler_) { channel_open_handler_(id); }

    return id;
  }

  /**
   * Close a logical channel.
   * Sends a CLOSE_CHANNEL control message.
   */
  void close_channel(ChannelId id) {
    {
      std::lock_guard<std::mutex> lock(channels_mutex_);
      open_channels_.erase(id);
    }

    // Send control message
    std::string ctrl(5, '\0');
    ctrl[0] = static_cast<char>(CTRL_CLOSE_CHANNEL);
    encode_u32(&ctrl[1], id);
    send_raw(CONTROL_CHANNEL, ctrl);

    // Fire local callback
    std::lock_guard<std::mutex> lock(cb_mutex_);
    if (channel_close_handler_) { channel_close_handler_(id); }
  }

  /**
   * Check if a channel is open.
   */
  bool is_channel_open(ChannelId id) const {
    std::lock_guard<std::mutex> lock(channels_mutex_);
    return open_channels_.count(id) > 0;
  }

  // ------------------------------------------------------------------
  // Sending
  // ------------------------------------------------------------------

  /**
   * Send data on a specific channel.
   * @return true if sent successfully.
   */
  bool send(ChannelId channel, const std::string &data) {
    return send_raw(channel, data);
  }

  bool send(ChannelId channel, const char *data, size_t len) {
    return send_raw(channel, std::string(data, len));
  }

  // ------------------------------------------------------------------
  // Callbacks
  // ------------------------------------------------------------------

  void on_message(ChannelMessageHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    message_handler_ = std::move(handler);
  }

  void on_channel_open(std::function<void(ChannelId)> handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    channel_open_handler_ = std::move(handler);
  }

  void on_channel_close(std::function<void(ChannelId)> handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    channel_close_handler_ = std::move(handler);
  }

  // ------------------------------------------------------------------
  // Dispatch loop
  // ------------------------------------------------------------------

  /**
   * Start the background dispatch thread that reads incoming frames
   * and routes them to the appropriate channel callbacks.
   */
  void start_dispatch() {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) { return; }

    dispatch_thread_ =
        std::thread(&WebSocketMultiplexer::dispatch_loop, this);
  }

  /**
   * Stop the dispatch thread.
   */
  void stop_dispatch() {
    running_.store(false);
    if (dispatch_thread_.joinable()) { dispatch_thread_.join(); }
  }

private:
  // ------------------------------------------------------------------
  // Frame encoding/decoding
  // ------------------------------------------------------------------

  /**
   * Encode a frame: [4-byte channel_id (big-endian)] [payload]
   */
  std::string encode_frame(ChannelId channel,
                           const std::string &payload) const {
    std::string frame;
    frame.reserve(4 + payload.size());
    frame.push_back(static_cast<char>((channel >> 24) & 0xFF));
    frame.push_back(static_cast<char>((channel >> 16) & 0xFF));
    frame.push_back(static_cast<char>((channel >> 8) & 0xFF));
    frame.push_back(static_cast<char>(channel & 0xFF));
    frame.append(payload);
    return frame;
  }

  /**
   * Decode a frame into channel ID and payload.
   * @return true if the frame was valid (at least 4 bytes).
   */
  bool decode_frame(const std::string &frame, ChannelId &channel,
                    std::string &payload) const {
    if (frame.size() < 4) { return false; }

    channel = (static_cast<uint32_t>(static_cast<uint8_t>(frame[0])) << 24) |
              (static_cast<uint32_t>(static_cast<uint8_t>(frame[1])) << 16) |
              (static_cast<uint32_t>(static_cast<uint8_t>(frame[2])) << 8) |
              (static_cast<uint32_t>(static_cast<uint8_t>(frame[3])));

    payload = frame.substr(4);
    return true;
  }

  /**
   * Encode a uint32 in big-endian into a 4-byte buffer.
   */
  static void encode_u32(char *buf, uint32_t val) {
    buf[0] = static_cast<char>((val >> 24) & 0xFF);
    buf[1] = static_cast<char>((val >> 16) & 0xFF);
    buf[2] = static_cast<char>((val >> 8) & 0xFF);
    buf[3] = static_cast<char>(val & 0xFF);
  }

  // ------------------------------------------------------------------
  // Raw send
  // ------------------------------------------------------------------
  bool send_raw(ChannelId channel, const std::string &payload) {
    std::string frame = encode_frame(channel, payload);

    if (ws_client_) {
      return ws_client_->send(frame);
    } else if (ws_) {
      return ws_->send(frame);
    }
    return false;
  }

  // ------------------------------------------------------------------
  // Dispatch loop
  // ------------------------------------------------------------------
  void dispatch_loop() {
    while (running_.load()) {
      std::string frame;
      ReadResult rr;

      if (ws_client_) {
        rr = ws_client_->read(frame);
      } else if (ws_) {
        rr = ws_->read(frame);
      } else {
        break;
      }

      if (rr == ReadResult::Fail) { break; }

      ChannelId channel = 0;
      std::string payload;
      if (!decode_frame(frame, channel, payload)) { continue; }

      Opcode op =
          (rr == ReadResult::Text) ? Opcode::Text : Opcode::Binary;

      // Control channel processing
      if (channel == CONTROL_CHANNEL && payload.size() >= 5) {
        uint8_t ctrl_op = static_cast<uint8_t>(payload[0]);
        ChannelId target_ch = decode_u32(payload.data() + 1);

        if (ctrl_op == CTRL_OPEN_CHANNEL) {
          {
            std::lock_guard<std::mutex> lock(channels_mutex_);
            open_channels_.insert(target_ch);
          }
          std::lock_guard<std::mutex> lock(cb_mutex_);
          if (channel_open_handler_) {
            channel_open_handler_(target_ch);
          }
          continue;
        } else if (ctrl_op == CTRL_CLOSE_CHANNEL) {
          {
            std::lock_guard<std::mutex> lock(channels_mutex_);
            open_channels_.erase(target_ch);
          }
          std::lock_guard<std::mutex> lock(cb_mutex_);
          if (channel_close_handler_) {
            channel_close_handler_(target_ch);
          }
          continue;
        }
      }

      // Regular data — dispatch to message handler
      std::lock_guard<std::mutex> lock(cb_mutex_);
      if (message_handler_) {
        message_handler_(channel, payload, op);
      }
    }
  }

  /**
   * Decode a big-endian uint32 from a 4-byte buffer.
   */
  static uint32_t decode_u32(const char *buf) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(buf[0])) << 24) |
           (static_cast<uint32_t>(static_cast<uint8_t>(buf[1])) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(buf[2])) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(buf[3])));
  }

  // ------------------------------------------------------------------
  // Members
  // ------------------------------------------------------------------
  WebSocket *ws_ = nullptr;
  WebSocketClient *ws_client_ = nullptr;

  std::atomic<ChannelId> next_channel_id_{1};
  std::unordered_set<ChannelId> open_channels_;
  mutable std::mutex channels_mutex_;

  ChannelMessageHandler message_handler_;
  std::function<void(ChannelId)> channel_open_handler_;
  std::function<void(ChannelId)> channel_close_handler_;
  std::mutex cb_mutex_;

  std::thread dispatch_thread_;
  std::atomic<bool> running_{false};
};

} // namespace ws

} // namespace httplib

#endif // CPPHTTPLIB_WS_WEBSOCKET_MULTIPLEXER_H
