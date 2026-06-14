#ifndef CPPHTTPLIB_WS_RECONNECTING_WS_H
#define CPPHTTPLIB_WS_RECONNECTING_WS_H

#include "httplib/core/config.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>

namespace httplib {

namespace ws {

/**
 * Connection state machine for ReconnectingWebSocketClient.
 */
enum class ConnectionState {
  Disconnected, ///< Not connected (initial state or after clean close)
  Connecting,   ///< Connection attempt in progress
  Connected,    ///< Successfully connected
  Reconnecting, ///< Disconnected unexpectedly; will retry
  Closed        ///< Permanently closed by user (no more reconnect attempts)
};

/**
 * Callback type for connection state transitions.
 */
using ConnectionStateCallback =
    std::function<void(ConnectionState old_state, ConnectionState new_state)>;

/**
 * Configuration for reconnect behavior and heartbeat.
 */
struct ReconnectConfig {
  time_t initial_delay_ms = 1000;     ///< First reconnect delay
  time_t max_delay_ms = 30000;        ///< Maximum reconnect delay
  double backoff_multiplier = 2.0;    ///< Exponential backoff factor
  double jitter_factor = 0.1;         ///< ±jitter as fraction of delay
  int max_reconnect_attempts = 0;     ///< 0 = unlimited
  time_t heartbeat_interval_sec = 30; ///< Ping interval (seconds)
  int max_missed_heartbeats = 3;      ///< Triggers reconnect if exceeded
};

/**
 * ReconnectingWebSocketClient — a WebSocket client with automatic reconnection.
 *
 * Features:
 *   - Exponential backoff with configurable jitter
 *   - Automatic heartbeat (ping/pong) monitoring
 *   - State machine: Disconnected → Connecting → Connected → Reconnecting
 *   - Callback-based event model (on_message, on_open, on_close, on_error)
 *   - Thread-safe send/close
 *   - SSL/TLS support (when CPPHTTPLIB_SSL_ENABLED is defined)
 *
 * Usage:
 * @code
 *   httplib::ws::ReconnectConfig cfg;
 *   cfg.initial_delay_ms = 500;
 *   cfg.max_reconnect_attempts = 10;
 *
 *   httplib::ws::ReconnectingWebSocketClient ws(
 *       "ws://localhost:8080/echo", cfg);
 *
 *   ws.on_message([](const std::string &msg, httplib::ws::Opcode op) {
 *     std::cout << "Received: " << msg << "\n";
 *   });
 *
 *   ws.connect();  // starts event loop in background thread
 *   ws.send("hello");
 *   // ...
 *   ws.close();
 * @endcode
 */
class ReconnectingWebSocketClient {
public:
  using MessageHandler =
      std::function<void(const std::string &msg, Opcode opcode)>;
  using ErrorHandler =
      std::function<void(Error error, const std::string &message)>;

  /**
   * Construct a reconnecting WebSocket client.
   * @param url     WebSocket URL (ws:// or wss://)
   * @param config  Reconnect and heartbeat configuration
   * @param headers Extra HTTP headers for the upgrade request
   */
  explicit ReconnectingWebSocketClient(
      const std::string &url, const ReconnectConfig &config = {},
      const Headers &headers = {})
      : url_(url), config_(config), headers_(headers) {}

  ~ReconnectingWebSocketClient() { close(); }

  // Non-copyable, non-movable
  ReconnectingWebSocketClient(const ReconnectingWebSocketClient &) = delete;
  ReconnectingWebSocketClient &
  operator=(const ReconnectingWebSocketClient &) = delete;

  // ------------------------------------------------------------------
  // Connection management
  // ------------------------------------------------------------------

  /**
   * Initiate connection and start the background event loop.
   * The event loop handles reconnection automatically.
   */
  void connect() {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) {
      return; // already running
    }
    user_closed_.store(false);
    reconnect_attempts_ = 0;
    event_thread_ = std::thread(&ReconnectingWebSocketClient::run_event_loop,
                                this);
  }

  /**
   * Gracefully close the connection.  No further reconnect attempts.
   */
  void close(CloseStatus status = CloseStatus::Normal,
             const std::string &reason = "") {
    user_closed_.store(true);
    bool was_running = running_.exchange(false);

    // Close the underlying WebSocket if open
    {
      std::lock_guard<std::mutex> lock(ws_mutex_);
      if (ws_client_ && ws_client_->is_open()) {
        ws_client_->close(status, reason);
      }
    }

    // Wake up the event loop
    cv_.notify_all();

    if (was_running && event_thread_.joinable()) {
      event_thread_.join();
    }

    if (heartbeat_thread_.joinable()) {
      heartbeat_thread_.join();
    }

    set_state(ConnectionState::Closed);
  }

  bool is_connected() const {
    return state_.load(std::memory_order_acquire) == ConnectionState::Connected;
  }

  ConnectionState state() const {
    return state_.load(std::memory_order_acquire);
  }

  // ------------------------------------------------------------------
  // Sending
  // ------------------------------------------------------------------

  /**
   * Send a text or binary message.
   * @return true if sent successfully, false if not connected.
   */
  bool send(const std::string &data) {
    std::lock_guard<std::mutex> lock(ws_mutex_);
    if (!ws_client_ || !ws_client_->is_open()) { return false; }
    return ws_client_->send(data);
  }

  bool send(const char *data, size_t len) {
    std::lock_guard<std::mutex> lock(ws_mutex_);
    if (!ws_client_ || !ws_client_->is_open()) { return false; }
    return ws_client_->send(data, len);
  }

  // ------------------------------------------------------------------
  // Callback registration
  // ------------------------------------------------------------------

  void on_message(MessageHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    message_handler_ = std::move(handler);
  }

  void on_state_change(ConnectionStateCallback handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    state_handler_ = std::move(handler);
  }

  void on_error(ErrorHandler handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    error_handler_ = std::move(handler);
  }

  void on_open(std::function<void()> handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    open_handler_ = std::move(handler);
  }

  void on_close(std::function<void(CloseStatus, const std::string &)> handler) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    close_handler_ = std::move(handler);
  }

  // ------------------------------------------------------------------
  // Configuration
  // ------------------------------------------------------------------

  void set_read_timeout(time_t sec, time_t usec = 0) {
    read_timeout_sec_ = sec;
    read_timeout_usec_ = usec;
  }

  void set_write_timeout(time_t sec, time_t usec = 0) {
    write_timeout_sec_ = sec;
    write_timeout_usec_ = usec;
  }

  void set_connection_timeout(time_t sec, time_t usec = 0) {
    connection_timeout_sec_ = sec;
    connection_timeout_usec_ = usec;
  }

#ifdef CPPHTTPLIB_SSL_ENABLED
  void set_ca_cert_path(const std::string &path) {
    ca_cert_path_ = path;
  }

  void enable_server_certificate_verification(bool enabled) {
    server_cert_verification_ = enabled;
  }
#endif

private:
  // ------------------------------------------------------------------
  // Event loop
  // ------------------------------------------------------------------
  void run_event_loop() {
    while (running_.load()) {
      if (user_closed_.load()) { break; }

      // Attempt connection
      set_state(ConnectionState::Connecting);
      bool connected = do_connect();

      if (connected) {
        set_state(ConnectionState::Connected);
        reconnect_attempts_ = 0;

        // Start heartbeat thread
        start_heartbeat();

        // Read loop
        read_loop();

        // Stop heartbeat
        stop_heartbeat();

        if (user_closed_.load()) { break; }
      }

      // Connection lost or failed
      if (!user_closed_.load() && running_.load()) {
        set_state(ConnectionState::Reconnecting);

        // Check attempt limit
        if (config_.max_reconnect_attempts > 0 &&
            reconnect_attempts_ >= config_.max_reconnect_attempts) {
          emit_error(Error::Connection,
                     "Maximum reconnect attempts reached");
          break;
        }

        // Calculate backoff delay
        time_t delay = calculate_backoff(reconnect_attempts_);
        reconnect_attempts_++;

        // Wait with interrupt support
        std::unique_lock<std::mutex> lock(cv_mutex_);
        cv_.wait_for(lock, std::chrono::milliseconds(delay), [this] {
          return !running_.load() || user_closed_.load();
        });
      }
    }

    running_.store(false);
  }

  // ------------------------------------------------------------------
  // Connect
  // ------------------------------------------------------------------
  bool do_connect() {
    try {
      auto client =
          std::unique_ptr<WebSocketClient>(
              new WebSocketClient(url_, headers_));

      if (!client->is_valid()) {
        emit_error(Error::Connection, "Invalid WebSocket URL");
        return false;
      }

      // Apply configuration
      client->set_read_timeout(read_timeout_sec_, read_timeout_usec_);
      client->set_write_timeout(write_timeout_sec_, write_timeout_usec_);
      client->set_connection_timeout(connection_timeout_sec_,
                                     connection_timeout_usec_);

#ifdef CPPHTTPLIB_SSL_ENABLED
      if (!ca_cert_path_.empty()) {
        client->set_ca_cert_path(ca_cert_path_);
      }
      client->enable_server_certificate_verification(
          server_cert_verification_);
#endif

      if (!client->connect()) {
        emit_error(Error::Connection, "WebSocket connect() failed");
        return false;
      }

      {
        std::lock_guard<std::mutex> lock(ws_mutex_);
        ws_client_ = std::move(client);
      }

      // Fire on_open callback
      std::lock_guard<std::mutex> lock(cb_mutex_);
      if (open_handler_) { open_handler_(); }

      return true;
    } catch (const std::exception &e) {
      emit_error(Error::Connection, e.what());
      return false;
    }
  }

  // ------------------------------------------------------------------
  // Read loop
  // ------------------------------------------------------------------
  void read_loop() {
    while (running_.load() && !user_closed_.load()) {
      std::string msg;
      ReadResult rr;

      {
        std::lock_guard<std::mutex> lock(ws_mutex_);
        if (!ws_client_ || !ws_client_->is_open()) { break; }
        rr = ws_client_->read(msg);
      }

      if (rr == ReadResult::Fail) {
        // Connection lost
        {
          std::lock_guard<std::mutex> lock(cb_mutex_);
          if (close_handler_) {
            close_handler_(CloseStatus::Abnormal, "Connection lost");
          }
        }
        break;
      }

      // Deliver message
      Opcode op = (rr == ReadResult::Text) ? Opcode::Text : Opcode::Binary;
      std::lock_guard<std::mutex> lock(cb_mutex_);
      if (message_handler_) { message_handler_(msg, op); }
    }
  }

  // ------------------------------------------------------------------
  // Heartbeat
  // ------------------------------------------------------------------
  void start_heartbeat() {
    heartbeat_running_.store(true);
    missed_heartbeats_.store(0);
    heartbeat_thread_ =
        std::thread(&ReconnectingWebSocketClient::heartbeat_loop, this);
  }

  void stop_heartbeat() {
    heartbeat_running_.store(false);
    heartbeat_cv_.notify_all();
    if (heartbeat_thread_.joinable()) { heartbeat_thread_.join(); }
  }

  void heartbeat_loop() {
    while (heartbeat_running_.load() && running_.load()) {
      // Wait for the heartbeat interval
      {
        std::unique_lock<std::mutex> lock(heartbeat_mutex_);
        heartbeat_cv_.wait_for(
            lock, std::chrono::seconds(config_.heartbeat_interval_sec),
            [this] {
              return !heartbeat_running_.load() || !running_.load();
            });
      }

      if (!heartbeat_running_.load() || !running_.load()) { break; }

      // Send ping
      bool ping_ok = false;
      {
        std::lock_guard<std::mutex> lock(ws_mutex_);
        if (ws_client_ && ws_client_->is_open()) {
          // Send an empty ping frame
          ping_ok = ws_client_->send("");
        }
      }

      if (!ping_ok) {
        int missed =
            missed_heartbeats_.fetch_add(1, std::memory_order_relaxed) + 1;
        if (missed >= config_.max_missed_heartbeats) {
          emit_error(Error::Connection,
                     "Heartbeat timeout: too many missed pings");
          // Force close to trigger reconnect
          {
            std::lock_guard<std::mutex> lock(ws_mutex_);
            if (ws_client_) { ws_client_->close(); }
          }
          break;
        }
      } else {
        missed_heartbeats_.store(0, std::memory_order_relaxed);
      }
    }
  }

  // ------------------------------------------------------------------
  // Backoff calculation
  // ------------------------------------------------------------------
  time_t calculate_backoff(int attempt) const {
    double delay = static_cast<double>(config_.initial_delay_ms) *
                   std::pow(config_.backoff_multiplier,
                            static_cast<double>(attempt));

    // Clamp to max
    if (delay > static_cast<double>(config_.max_delay_ms)) {
      delay = static_cast<double>(config_.max_delay_ms);
    }

    // Add jitter
    if (config_.jitter_factor > 0.0) {
      thread_local std::mt19937 rng(std::random_device{}());
      double jitter_range = delay * config_.jitter_factor;
      std::uniform_real_distribution<double> dist(-jitter_range, jitter_range);
      delay += dist(rng);
    }

    return static_cast<time_t>(std::max(delay, 1.0));
  }

  // ------------------------------------------------------------------
  // State management
  // ------------------------------------------------------------------
  void set_state(ConnectionState new_state) {
    ConnectionState old = state_.exchange(new_state, std::memory_order_acq_rel);
    if (old != new_state) {
      std::lock_guard<std::mutex> lock(cb_mutex_);
      if (state_handler_) { state_handler_(old, new_state); }
    }
  }

  // ------------------------------------------------------------------
  // Error reporting
  // ------------------------------------------------------------------
  void emit_error(Error err, const std::string &message) {
    std::lock_guard<std::mutex> lock(cb_mutex_);
    if (error_handler_) { error_handler_(err, message); }
  }

  // ------------------------------------------------------------------
  // Members
  // ------------------------------------------------------------------
  std::string url_;
  ReconnectConfig config_;
  Headers headers_;

  // Underlying WebSocket client
  std::unique_ptr<WebSocketClient> ws_client_;
  std::mutex ws_mutex_;

  // State
  std::atomic<ConnectionState> state_{ConnectionState::Disconnected};
  std::atomic<bool> running_{false};
  std::atomic<bool> user_closed_{false};
  int reconnect_attempts_ = 0;

  // Callbacks
  MessageHandler message_handler_;
  ConnectionStateCallback state_handler_;
  ErrorHandler error_handler_;
  std::function<void()> open_handler_;
  std::function<void(CloseStatus, const std::string &)> close_handler_;
  std::mutex cb_mutex_;

  // Event loop thread
  std::thread event_thread_;
  std::mutex cv_mutex_;
  std::condition_variable cv_;

  // Heartbeat thread
  std::thread heartbeat_thread_;
  std::atomic<bool> heartbeat_running_{false};
  std::atomic<int> missed_heartbeats_{0};
  std::mutex heartbeat_mutex_;
  std::condition_variable heartbeat_cv_;

  // Timeouts
  time_t read_timeout_sec_ = CPPHTTPLIB_WEBSOCKET_READ_TIMEOUT_SECOND;
  time_t read_timeout_usec_ = 0;
  time_t write_timeout_sec_ = CPPHTTPLIB_CLIENT_WRITE_TIMEOUT_SECOND;
  time_t write_timeout_usec_ = CPPHTTPLIB_CLIENT_WRITE_TIMEOUT_USECOND;
  time_t connection_timeout_sec_ = CPPHTTPLIB_CONNECTION_TIMEOUT_SECOND;
  time_t connection_timeout_usec_ = CPPHTTPLIB_CONNECTION_TIMEOUT_USECOND;

  // SSL
#ifdef CPPHTTPLIB_SSL_ENABLED
  std::string ca_cert_path_;
  bool server_cert_verification_ = true;
#endif
};

} // namespace ws

} // namespace httplib

#endif // CPPHTTPLIB_WS_RECONNECTING_WS_H
